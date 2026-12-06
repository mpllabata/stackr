#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <string>

#include "LoopEngine.h"
#include "RcSync.h"

//==============================================================================
/**
    Groups (M12, replaces the M4 "sections") - pure, allocation-free logic.

    Every track belongs to exactly ONE of up to four groups A-D. A group has a Mode:
      Free       plays independently (default; with every track in A this is a plain looper)
      Exclusive  one of the "exclusive set": exactly one set group is LIVE, the others are silent
      Step       like Exclusive, and also an ordered step of the Sequence (A-D order)

    The exclusive set is every Exclusive or Step group; Free groups are never touched.
    A change of the LIVE group is queued (message thread) and executes in the audio callback at a
    sample-exact moment (timing: Immediate / Loop end / Next bar). Step groups can also count repeats
    of their own cycle and advance by themselves (Sequence advance = Auto).

    Threading: GroupsConfig is a value type edited on the message thread and published as ONE 64-bit
    atomic word (GroupControl::publish). GroupRuntime::plan() runs in the audio callback, reads the
    shared atomics and the per-track views and returns a small fixed-size BlockPlan; the caller runs the
    block in pieces around the plan's events (runBlockWithEvents). No allocation, no locks.

    Precise definitions (see docs/superpowers/specs/2026-10-24-groups-design.md):
      cycle track  the longest PLAYING/OVERDUBBING track of the live group (lowest index on ties)
      cycle        one pass of the cycle track; a "repeat" is one completed cycle
      loop end     the next wrap of the live group's cycle track (the master boundary if none is playing)
*/
namespace groups
{
constexpr int MAX_TRACKS = 4;
constexpr int MAX_GROUPS = 4;
constexpr int STOP_TARGET = 4;      ///< request target meaning "stop the live group" (end of the sequence)

enum class Mode         : int { Free = 0, Exclusive = 1, Step = 2 };
enum class Timing       : int { Immediate = 0, LoopEnd = 1, NextBar = 2 };
enum class Outgoing     : int { Cut = 0, FadeOut = 1, LetFinish = 2 };
enum class Incoming     : int { StartNow = 0, FadeIn = 1 };
enum class AfterRepeats : int { KeepLooping = 0, NextStep = 1, BackToFirst = 2 };
enum class Advance      : int { Manual = 0, Auto = 1 };
enum class EndOfList    : int { StartOver = 0, Stop = 1, KeepLast = 2 };

/** Request-only timing override values (GroupControl::requestSwitch). -1 = the target group's own setting. */
constexpr int TIMING_OWN = -1;
constexpr int TIMING_MASTER_BOUNDARY = 3;   ///< internal: the next master boundary (a queued record start lands there)
constexpr int TIMING_RECORD_NOW = 4;        ///< internal: a record press switches NOW: outgoing groups get a short fixed cut (RECORD_CUT_MS)

constexpr int NUM_REPEATS = 5;
constexpr int REPEAT_VALUES[NUM_REPEATS] = { 1, 2, 4, 8, 0 };   ///< 0 = infinite
constexpr int NUM_FADES = 5;
constexpr int FADE_MS[NUM_FADES] = { 0, 100, 250, 500, 1000 }; ///< 0 = auto (one beat, or 250 ms without a tempo grid)
constexpr int AUTO_FADE_FALLBACK_MS = 250;
constexpr int DECLICK_MS = 30;     ///< "Cut" outgoing transition: a short de-click fade, never a hard cut
constexpr int START_MS   = 10;     ///< "Start now" incoming: a short de-click fade-in
constexpr int RECORD_CUT_MS = 10;  ///< old group when a record press switches instantly: quick de-click fade
constexpr int FINISH_MS  = 3;      ///< micro fade when a Let-it-finish track stops at its own loop end
constexpr int MAX_REPEAT_COUNT = 9999;

//==============================================================================
struct GroupSettings
{
    Mode         mode     = Mode::Free;
    Timing       timing   = Timing::LoopEnd;        ///< when a change TO this group executes
    Outgoing     outgoing = Outgoing::Cut;          ///< what THIS group does when it is left
    Incoming     incoming = Incoming::StartNow;     ///< how THIS group starts when it becomes live
    int          repeats  = NUM_REPEATS - 1;        ///< index into REPEAT_VALUES (default: infinite)
    AfterRepeats after    = AfterRepeats::KeepLooping;
    /** Message-thread-only (NOT in pack()): pressing record on an EMPTY track of this group while another exclusive
        group plays switches right away (the old group stops with a 10 ms fade, the recording starts at the press).
        false = the switch follows `timing` like any other press (the recording waits for the master boundary). */
    bool         instantRecord = true;

    bool operator== (const GroupSettings& o) const noexcept
    {
        return mode == o.mode && timing == o.timing && outgoing == o.outgoing && incoming == o.incoming
            && repeats == o.repeats && after == o.after && instantRecord == o.instantRecord;
    }
};

//==============================================================================
struct GroupsConfig
{
    std::array<int, MAX_TRACKS>          groupOf {};     ///< track -> group (0..3); default all in A
    std::array<GroupSettings, MAX_GROUPS> g {};
    std::array<std::string, MAX_GROUPS>  names {};       ///< message thread only (not published); empty = "Group X"
    Advance   advance   = Advance::Manual;
    EndOfList endOfList = EndOfList::StartOver;
    int       fadeIdx   = 0;                             ///< index into FADE_MS (0 = auto)

    //----------------------------------------------------------------------
    static GroupsConfig makeDefault() { return {}; }

    static char letter (int group) noexcept { return (char) ('A' + std::clamp (group, 0, MAX_GROUPS - 1)); }
    std::string displayName (int group) const
    {
        group = std::clamp (group, 0, MAX_GROUPS - 1);
        return names[(size_t) group].empty() ? std::string ("Group ") + letter (group) : names[(size_t) group];
    }

    int  groupForTrack (int t) const noexcept { return groupOf[(size_t) std::clamp (t, 0, MAX_TRACKS - 1)]; }
    bool inSet (int group) const noexcept { return group >= 0 && group < MAX_GROUPS && g[(size_t) group].mode != Mode::Free; }
    bool isStep (int group) const noexcept { return group >= 0 && group < MAX_GROUPS && g[(size_t) group].mode == Mode::Step; }
    bool anyInSet() const noexcept { for (int i = 0; i < MAX_GROUPS; ++i) if (inSet (i)) return true; return false; }

    int trackMask (int group) const noexcept
    {
        int m = 0;
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (groupOf[(size_t) t] == group) m |= 1 << t;
        return m;
    }
    int trackCount (int group) const noexcept
    {
        int n = 0;
        for (int t = 0; t < MAX_TRACKS; ++t) n += groupOf[(size_t) t] == group ? 1 : 0;
        return n;
    }
    int firstTrack (int group) const noexcept
    {
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (groupOf[(size_t) t] == group) return t;
        return -1;
    }
    /** Groups that own at least one track, in A-D order. */
    int numUsedGroups() const noexcept { int n = 0; for (int i = 0; i < MAX_GROUPS; ++i) n += trackCount (i) > 0 ? 1 : 0; return n; }
    /** Lowest group index that owns no track, or -1. */
    int firstUnusedGroup() const noexcept { for (int i = 0; i < MAX_GROUPS; ++i) if (trackCount (i) == 0) return i; return -1; }
    /** Position (0-based) of a step group among the step groups that own tracks; -1 if it is not a step. */
    int stepIndex (int group) const noexcept
    {
        if (! isStep (group)) return -1;
        int n = 0;
        for (int i = 0; i < group; ++i) n += (isStep (i) && trackCount (i) > 0) ? 1 : 0;
        return n;
    }
    int numSteps() const noexcept { int n = 0; for (int i = 0; i < MAX_GROUPS; ++i) n += (isStep (i) && trackCount (i) > 0) ? 1 : 0; return n; }

    int repeatCount (int group) const noexcept { return REPEAT_VALUES[std::clamp (g[(size_t) std::clamp (group, 0, MAX_GROUPS - 1)].repeats, 0, NUM_REPEATS - 1)]; }  ///< 0 = infinite

    bool operator== (const GroupsConfig& o) const noexcept
    {
        return groupOf == o.groupOf && g == o.g && names == o.names && advance == o.advance
            && endOfList == o.endOfList && fadeIdx == o.fadeIdx;
    }
    bool operator!= (const GroupsConfig& o) const noexcept { return ! (*this == o); }

    //----------------------------------------------------------------------
    /** Move a track into a group (clamped). Returns true if it changed. */
    bool moveTrack (int track, int group) noexcept
    {
        if (track < 0 || track >= MAX_TRACKS || group < 0 || group >= MAX_GROUPS || groupOf[(size_t) track] == group)
            return false;
        groupOf[(size_t) track] = group;
        return true;
    }

    /** Groups that own no track are reset to defaults (no stale mode / name). */
    void normalise() noexcept
    {
        for (int i = 0; i < MAX_GROUPS; ++i)
            if (trackCount (i) == 0) { g[(size_t) i] = GroupSettings {}; names[(size_t) i].clear(); }
    }

    /** UI move (drag, menu, page): moves the track, and if that creates a NEW group it inherits the settings of the
        group the track came from. Splitting a Free group makes both halves Exclusive (a Free/Free split would do
        nothing). Empty groups are reset. Returns true if anything changed. */
    bool moveTrackSmart (int track, int group) noexcept
    {
        if (track < 0 || track >= MAX_TRACKS || group < 0 || group >= MAX_GROUPS)
            return false;
        const int from = groupOf[(size_t) track];
        if (from == group)
            return false;
        const bool createsGroup = trackCount (group) == 0;
        groupOf[(size_t) track] = group;
        if (createsGroup)
        {
            g[(size_t) group] = g[(size_t) from];
            names[(size_t) group].clear();
            if (g[(size_t) group].mode == Mode::Free)
            {
                g[(size_t) group].mode = Mode::Exclusive;
                if (trackCount (from) > 0) g[(size_t) from].mode = Mode::Exclusive;
            }
        }
        normalise();
        return true;
    }

    /** Lock-free publication: one 64-bit word (names are not part of it).
        bits 0-7 groupOf (2 each) | 8-55 per group 12 bits: mode2 timing2 outgoing2 incoming1 repeats3 after2
        | 56 advance | 57-58 endOfList | 59-61 fade index */
    uint64_t pack() const noexcept
    {
        uint64_t w = 0;
        for (int t = 0; t < MAX_TRACKS; ++t)
            w |= (uint64_t) (groupOf[(size_t) t] & 3) << (2 * t);
        for (int i = 0; i < MAX_GROUPS; ++i)
        {
            const auto& s = g[(size_t) i];
            uint64_t b = (uint64_t) ((int) s.mode & 3)
                       | (uint64_t) ((int) s.timing & 3) << 2
                       | (uint64_t) ((int) s.outgoing & 3) << 4
                       | (uint64_t) ((int) s.incoming & 1) << 6
                       | (uint64_t) (s.repeats & 7) << 7
                       | (uint64_t) ((int) s.after & 3) << 10;
            w |= b << (8 + 12 * i);
        }
        w |= (uint64_t) ((int) advance & 1) << 56;
        w |= (uint64_t) ((int) endOfList & 3) << 57;
        w |= (uint64_t) (fadeIdx & 7) << 59;
        return w;
    }

    /** Never fails: out-of-range fields are clamped to valid values. */
    static GroupsConfig unpack (uint64_t w) noexcept
    {
        GroupsConfig c;
        for (int t = 0; t < MAX_TRACKS; ++t)
            c.groupOf[(size_t) t] = (int) ((w >> (2 * t)) & 3u);
        for (int i = 0; i < MAX_GROUPS; ++i)
        {
            const uint64_t b = (w >> (8 + 12 * i)) & 0xFFFu;
            auto& s = c.g[(size_t) i];
            s.mode     = (Mode) std::min ((int) (b & 3u), 2);
            s.timing   = (Timing) std::min ((int) ((b >> 2) & 3u), 2);
            s.outgoing = (Outgoing) std::min ((int) ((b >> 4) & 3u), 2);
            s.incoming = (Incoming) (int) ((b >> 6) & 1u);
            s.repeats  = std::min ((int) ((b >> 7) & 7u), NUM_REPEATS - 1);
            s.after    = (AfterRepeats) std::min ((int) ((b >> 10) & 3u), 2);
        }
        c.advance   = (Advance) (int) ((w >> 56) & 1u);
        c.endOfList = (EndOfList) std::min ((int) ((w >> 57) & 3u), 2);
        c.fadeIdx   = std::min ((int) ((w >> 59) & 7u), NUM_FADES - 1);
        return c;
    }

    //----------------------------------------------------------------------
    // JSON persistence (Groups.cpp). fromJson never throws; false on anything malformed (out untouched).
    // Accepts the legacy M4 "sections" format too (migration, see fromLegacySectionsJson).
    std::string toJson() const;
    static bool fromJson (const std::string& text, GroupsConfig& out);
    /** True if the text is a legacy {"sections":[...]} layout. */
    static bool isLegacySectionsJson (const std::string& text);

    // Presets (UI buttons). Keep track assignment unless the preset needs it.
    static GroupsConfig presetAllFree();
    /** "Verse / chorus": tracks 1-2 = Verse, 3-4 = Chorus; both Exclusive, change at loop end, let it finish. */
    static GroupsConfig presetVerseChorus();
    /** "Song in steps": one track per group, all Step, Auto advance, 4 repeats then next step, then stop. */
    static GroupsConfig presetSongInSteps();
};

//==============================================================================
// Pure planning helpers.

using TrackStates = std::array<LoopState, MAX_TRACKS>;

struct TrackView
{
    LoopState state  = LoopState::Empty;
    int64_t   length = 0;     ///< loop length in samples (0 = none)
    int64_t   pos    = 0;     ///< playhead (next sample to play) at the START of the block
};
using TrackViews = std::array<TrackView, MAX_TRACKS>;

inline bool isSounding (LoopState s) noexcept { return s == LoopState::Playing || s == LoopState::Overdubbing; }
inline bool hasContent (LoopState s) noexcept { return s != LoopState::Empty; }   // an Armed track = the user is recording into it

inline bool groupHasContent (const GroupsConfig& c, int group, const TrackViews& tv) noexcept
{
    for (int t = 0; t < MAX_TRACKS; ++t)
        if (c.groupOf[(size_t) t] == group && hasContent (tv[(size_t) t].state)) return true;
    return false;
}

/** Longest sounding track of a group (the one whose wrap defines "loop end" and counts repeats); -1 if none. */
inline int cycleTrack (const GroupsConfig& c, int group, const TrackViews& tv) noexcept
{
    int best = -1;
    int64_t bestLen = 0;
    for (int t = 0; t < MAX_TRACKS; ++t)
    {
        const auto& v = tv[(size_t) t];
        if (c.groupOf[(size_t) t] == group && isSounding (v.state) && v.length > bestLen)
        {
            best = t;
            bestLen = v.length;
        }
    }
    return best;
}

/** Samples until the playhead wraps (0 = it is at the start now). */
inline int64_t samplesToWrap (int64_t length, int64_t pos) noexcept
{
    if (length <= 0) return 0;
    const int64_t p = ((pos % length) + length) % length;
    return p == 0 ? 0 : length - p;
}

/** Samples since the playhead last wrapped (0 = at the start). */
inline int64_t samplesSinceWrap (int64_t length, int64_t pos) noexcept
{
    if (length <= 0) return 0;
    return ((pos % length) + length) % length;
}

//------------------------------------------------------------------------------
enum class StepKind : uint8_t { Stay, Go, StopSequence };
struct StepResult
{
    StepKind kind = StepKind::Stay;
    int target = -1;          ///< Go: the group to go to (may equal `from`: restart the counter only)
};

using ContentMask = std::array<bool, MAX_GROUPS>;

inline ContentMask contentMask (const GroupsConfig& c, const TrackViews& tv) noexcept
{
    ContentMask m {};
    for (int i = 0; i < MAX_GROUPS; ++i)
        m[(size_t) i] = groupHasContent (c, i, tv);
    return m;
}

/** First step group (with content) strictly after `from` in A-D order, or -1. */
inline int stepAfter (const GroupsConfig& c, int from, const ContentMask& has) noexcept
{
    for (int i = from + 1; i < MAX_GROUPS; ++i)
        if (c.isStep (i) && has[(size_t) i]) return i;
    return -1;
}
inline int firstStep (const GroupsConfig& c, const ContentMask& has) noexcept { return stepAfter (c, -1, has); }
inline int stepBefore (const GroupsConfig& c, int from, const ContentMask& has) noexcept
{
    for (int i = std::min (from, MAX_GROUPS) - 1; i >= 0; --i)
        if (c.isStep (i) && has[(size_t) i]) return i;
    return -1;
}

/** "Next step" from `from` (the live group, or the queued one; -1 = none). Empty step groups are skipped.
    - from a Step (or Exclusive) group with a later step: Go it.
    - past the last step: the sequence's End of list rule (Start over / Stop / Keep last).
    - from a non-step group with no later step: the first step (a plain jump into the sequence). */
/** With no Step groups the sequence keys cycle through the Exclusive groups that have content (keeps migrated
    "next section" pedals working): the next/previous one after `from`, wrapping around. */
inline StepResult cycleExclusive (const GroupsConfig& c, int from, int dir, const ContentMask& has) noexcept
{
    for (int i = 1; i <= MAX_GROUPS; ++i)
    {
        const int g = (((from + dir * i) % MAX_GROUPS) + MAX_GROUPS) % MAX_GROUPS;
        if (g != from && c.g[(size_t) g].mode == Mode::Exclusive && has[(size_t) g])
            return { StepKind::Go, g };
    }
    return {};
}

inline StepResult nextStep (const GroupsConfig& c, int from, const ContentMask& has) noexcept
{
    if (c.numSteps() == 0)
        return cycleExclusive (c, from, +1, has);
    const int n = stepAfter (c, from, has);
    if (n >= 0)
        return { StepKind::Go, n };

    if (! c.isStep (from))                         // not in the sequence: enter it at the first step
    {
        const int f = firstStep (c, has);
        return f >= 0 ? StepResult { StepKind::Go, f } : StepResult {};
    }
    switch (c.endOfList)                           // `from` is the last (non-empty) step
    {
        case EndOfList::StartOver: { const int f = firstStep (c, has); return f >= 0 ? StepResult { StepKind::Go, f } : StepResult {}; }
        case EndOfList::Stop:      return { StepKind::StopSequence, -1 };
        case EndOfList::KeepLast:  break;
    }
    return {};
}

/** "Previous step": the nearest earlier step with content. No wrap-around (stage-safe): Stay at the first. */
inline StepResult prevStep (const GroupsConfig& c, int from, const ContentMask& has) noexcept
{
    if (c.numSteps() == 0)
        return cycleExclusive (c, from < 0 ? MAX_GROUPS : from, -1, has);
    const int p = stepBefore (c, from < 0 ? MAX_GROUPS : from, has);
    return p >= 0 ? StepResult { StepKind::Go, p } : StepResult {};
}

/** What an automatic advance does when the repeat count of `cur` completes (Advance::Auto only). */
inline StepResult autoAdvance (const GroupsConfig& c, int cur, const ContentMask& has) noexcept
{
    if (! c.isStep (cur)) return {};
    switch (c.g[(size_t) cur].after)
    {
        case AfterRepeats::KeepLooping: return {};
        case AfterRepeats::NextStep:    return nextStep (c, cur, has);
        case AfterRepeats::BackToFirst: { const int f = firstStep (c, has); return f >= 0 ? StepResult { StepKind::Go, f } : StepResult {}; }
    }
    return {};
}

//------------------------------------------------------------------------------
enum class TrackAction : uint8_t
{
    None,
    FadeOut,       ///< sounding in an outgoing group: fade, then stop (an overdub is ended first)
    LetFinish,     ///< sounding in an outgoing group: end any overdub, keep playing until its own loop end, then stop
    StartTop,      ///< stopped in the incoming group: start from the top of its loop with a fade-in
    StartRejoin,   ///< stopped in the incoming group: rejoin the master timeline (phase-locked), fade-in
    Resume,        ///< sounding (maybe fading out / finishing) in the incoming group: keep playing, fade back in
    CancelArm,     ///< armed record start in an outgoing group: drop it
    StopNow,       ///< the track is exactly at its loop end: stop right here (its wrap fade has already ended), no audio after
    ArmWrapFade    ///< (re)arm the track's positional fade that ENDS at its loop end over `fade` samples (0 = disarm)
};

struct TrackCmd
{
    TrackAction action = TrackAction::None;
    int fade = 0;                 ///< fade length in samples
    bool operator== (const TrackCmd& o) const noexcept { return action == o.action && fade == o.fade; }
};
using ChangePlan = std::array<TrackCmd, MAX_TRACKS>;

struct FadeTimes { int declick = 1; int start = 1; int fade = 1; int finish = 1; };

inline int msToSamples (double sr, int ms) noexcept { return std::max (1, (int) (sr * (double) ms / 1000.0)); }

/** The group fade length in samples: the configured time, or (auto) one beat / 250 ms. */
inline int fadeSamplesFor (const GroupsConfig& c, int64_t beatSamples, double sr) noexcept
{
    const int ms = FADE_MS[std::clamp (c.fadeIdx, 0, NUM_FADES - 1)];
    if (ms > 0) return msToSamples (sr, ms);
    if (beatSamples > 0) return (int) std::min<int64_t> (beatSamples, (int64_t) (sr * 4.0));
    return msToSamples (sr, AUTO_FADE_FALLBACK_MS);
}

inline FadeTimes makeFadeTimes (const GroupsConfig& c, int64_t beatSamples, double sr) noexcept
{
    return { msToSamples (sr, DECLICK_MS), msToSamples (sr, START_MS), fadeSamplesFor (c, beatSamples, sr), msToSamples (sr, FINISH_MS) };
}

/** What each track does when the live group changes to `target` (-1 = stop the live group, nobody starts).
    `fromTop`: the incoming group starts from the top of its loops (change at a loop boundary) instead of
    rejoining the master timeline (Immediate). Free groups are never touched. */
inline ChangePlan planChange (const GroupsConfig& c, int target, bool fromTop, const TrackViews& tv, const FadeTimes& ft,
                              const std::array<bool, MAX_TRACKS>& atWrap = {}, bool quickCut = false) noexcept
{
    ChangePlan p {};
    for (int t = 0; t < MAX_TRACKS; ++t)
    {
        const int grp = c.groupOf[(size_t) t];
        const auto st = tv[(size_t) t].state;
        if (! c.inSet (grp))
            continue;

        if (grp == target)
        {
            const int fade = c.g[(size_t) grp].incoming == Incoming::FadeIn ? ft.fade : ft.start;
            if (st == LoopState::Stopped)
                p[(size_t) t] = { fromTop ? TrackAction::StartTop : TrackAction::StartRejoin, fade };
            else if (st == LoopState::Playing)
                p[(size_t) t] = { TrackAction::Resume, fade };
            continue;
        }

        // outgoing (every other set group; normally only the live one has anything sounding)
        const auto out = quickCut ? Outgoing::Cut : c.g[(size_t) grp].outgoing;   // record press: always a short cut
        if (isSounding (st))
        {
            switch (out)
            {
                // A track that wraps exactly at the change must not play its downbeat under the incoming group:
                // Cut / Let it finish stop it right at the wrap (the loop tail is already faded by the seam fade).
                case Outgoing::Cut:       p[(size_t) t] = atWrap[(size_t) t] ? TrackCmd { TrackAction::StopNow, 0 } : TrackCmd { TrackAction::FadeOut, ft.declick }; break;
                case Outgoing::FadeOut:   p[(size_t) t] = { TrackAction::FadeOut, ft.fade };    break;
                case Outgoing::LetFinish: p[(size_t) t] = atWrap[(size_t) t] ? TrackCmd { TrackAction::StopNow, 0 } : TrackCmd { TrackAction::LetFinish, ft.declick }; break;
            }
        }
        else if (st == LoopState::Armed)
            p[(size_t) t] = { TrackAction::CancelArm, 0 };
    }
    return p;
}

//------------------------------------------------------------------------------
// Block context + change timing.

struct BlockCtx
{
    int            numSamples = 0;
    MasterTimeline tl;                   ///< clock at the START of the block
    int64_t        grace = 0;            ///< rcsync::graceSamples
    int64_t        barSamples = 0;       ///< tempo grid bar length (0 = no grid)
    int64_t        beatSamples = 0;      ///< tempo grid beat length (0 = no grid)
    double         sampleRate = 48000.0;
    TrackViews     tracks {};
};

/** Offset (from the block start) of the next master-loop boundary; a boundary passed within `grace` counts as now. */
inline int64_t masterBoundaryOffset (const MasterTimeline& tl, int64_t grace) noexcept
{
    if (! tl.isActive() || ! tl.running)
        return 0;
    const auto phase = rcsync::phaseOf (tl.clock, tl.masterLength);
    if (phase > 0 && phase <= grace)
        return 0;
    return rcsync::samplesToNextBoundary (tl.clock, tl.masterLength);
}

/** When a change with `timing` executes, in samples from the block start (may be >= numSamples: not yet).
    Immediate: now. Loop end: the live group's cycle-track wrap (a wrap passed within `grace` counts as now);
    with nothing sounding in the group, the next master boundary (or now with no master).
    Next bar: the next bar line of the tempo grid on the master clock; with no grid / no running master it
    falls back to Loop end. */
inline int64_t changeOffset (int timing, const BlockCtx& ctx, int cycle) noexcept
{
    if (timing == (int) Timing::Immediate || timing == TIMING_RECORD_NOW)
        return 0;
    if (timing == (int) Timing::NextBar && ctx.barSamples > 0 && ctx.tl.isActive() && ctx.tl.running)
    {
        const auto phase = rcsync::phaseOf (ctx.tl.clock, ctx.barSamples);
        if (phase > 0 && phase <= ctx.grace) return 0;
        return rcsync::samplesToNextBoundary (ctx.tl.clock, ctx.barSamples);
    }
    if (timing == TIMING_MASTER_BOUNDARY || cycle < 0)
        return masterBoundaryOffset (ctx.tl, ctx.grace);

    const auto& v = ctx.tracks[(size_t) cycle];
    const auto since = samplesSinceWrap (v.length, v.pos);
    if (since == 0 || since <= ctx.grace)
        return 0;
    return v.length - since;
}

//------------------------------------------------------------------------------
/** Hint: exactly one Exclusive/Step group has tracks and a Free group has tracks too. Free groups play through and are
    never stopped by a switch, so the user probably wants that group Exclusive as well. Returns the Free group (the
    first one), or -1 for no hint. Pure; the UI shows "make it Exclusive too?" with a one-click button. */
inline int freeSiblingHint (const GroupsConfig& c) noexcept
{
    int setGroups = 0, freeGroup = -1;
    for (int g = 0; g < MAX_GROUPS; ++g)
    {
        if (c.trackCount (g) == 0) continue;
        if (c.inSet (g)) ++setGroups;
        else if (freeGroup < 0) freeGroup = g;
    }
    return setGroups == 1 ? freeGroup : -1;
}

//------------------------------------------------------------------------------
// Press planning (message thread): what a track press does about groups.

enum class PressPlan
{
    Proceed,                 ///< no group involvement: do the normal action
    QueueThenProceed,        ///< do the normal action (Empty -> record), THEN queue this track's group
    QueueOnly,               ///< queue a change to the track's group; the change itself starts the track
    CancelQueueThenProceed,  ///< drop the pending change, then the normal action
    CancelQueueOnly,         ///< toggle the pending change off; no track action
    HandoffThenProceed,      ///< record press on an EMPTY track while another set group RECORDS: close that recording at the press, then QueueThenProceed
    Refuse                   ///< a recording is in progress in another set group: ignore (stage-safe)
};

inline PressPlan planPress (const GroupsConfig& c, int track, LoopState state,
                            int current, int queued, bool otherSetGroupRecording) noexcept
{
    const int grp = c.groupForTrack (track);
    if (! c.inSet (grp))
        return PressPlan::Proceed;

    if (grp == current)
        return queued >= 0 ? PressPlan::CancelQueueThenProceed : PressPlan::Proceed;

    if (otherSetGroupRecording)
        return state == LoopState::Empty && c.g[(size_t) grp].instantRecord ? PressPlan::HandoffThenProceed : PressPlan::Refuse;

    if (queued == grp)
    {
        if (state == LoopState::Armed)   return PressPlan::CancelQueueThenProceed;
        if (state == LoopState::Stopped || state == LoopState::Playing || state == LoopState::Overdubbing)
            return PressPlan::CancelQueueOnly;
        return PressPlan::Proceed;
    }

    switch (state)
    {
        case LoopState::Empty:       return PressPlan::QueueThenProceed;
        case LoopState::Stopped:
        case LoopState::Playing:
        case LoopState::Overdubbing: return PressPlan::QueueOnly;
        case LoopState::Recording:
        case LoopState::Armed:       return PressPlan::Proceed;   // already underway
    }
    return PressPlan::Proceed;
}

/** Record press on an EMPTY track of an inactive set group with `instantRecord`: may the master clock restart at the
    recording's start? Only when nothing outside the exclusive set is sounding or armed (a Free track must not jump)
    and the target group has no other content (it would start on the old grid at the same moment). The audio thread
    additionally refuses while drums run. Otherwise the new recording is anchored to the CURRENT grid (origin = press clock). */
inline bool recordMayReanchor (const GroupsConfig& c, int track, const TrackStates& st) noexcept
{
    const int grp = c.groupForTrack (track);
    for (int t = 0; t < MAX_TRACKS; ++t)
    {
        if (t == track) continue;
        const int g = c.groupOf[(size_t) t];
        const auto s = st[(size_t) t];
        if (! c.inSet (g))
        {
            if (isSounding (s) || s == LoopState::Recording || s == LoopState::Armed)
                return false;
        }
        else if (g == grp && s != LoopState::Empty)
            return false;
    }
    return true;
}

//==============================================================================
/** Shared (message <-> audio) group state. */
class GroupControl
{
public:
    void publish (const GroupsConfig& c) noexcept { packed.store (c.pack(), std::memory_order_release); }
    GroupsConfig config() const noexcept { return GroupsConfig::unpack (packed.load (std::memory_order_acquire)); }

    /** The live group (-1 = none). */
    int current() const noexcept { return currentGroup.load (std::memory_order_acquire); }
    /** The group of the pending change, STOP_TARGET for a pending "stop the sequence", -1 if nothing is queued. */
    int queued() const noexcept { return decodeTarget (queueWord.load (std::memory_order_acquire)); }
    /** Completed cycles of the live group since it went live. */
    int repeatsDone() const noexcept { return repeatDone.load (std::memory_order_acquire); }
    /** Bumped on every executed change (the UI animates on it); lastFrom() is the group that was left (-1 none). */
    int changeSerial() const noexcept { return serial.load (std::memory_order_acquire); }
    int lastFrom() const noexcept { return fromGroup.load (std::memory_order_acquire); }

    /** MESSAGE THREAD. timingOverride: TIMING_OWN, a Timing value, TIMING_MASTER_BOUNDARY or TIMING_RECORD_NOW. */
    void requestSwitch (int group, int timingOverride = TIMING_OWN) noexcept
    {
        queueWord.store (encode (group, timingOverride), std::memory_order_release);
    }
    void requestStop (int timingOverride = (int) Timing::LoopEnd) noexcept { requestSwitch (STOP_TARGET, timingOverride); }
    void cancelSwitch() noexcept { queueWord.store (0, std::memory_order_release); }
    /** MESSAGE THREAD, init / clear / session load: set the live group, drop any queue, restart the counter and
        make the audio thread forget its "let it finish" marks (resetSerial). */
    void setCurrent (int group) noexcept
    {
        pendingWord.store (0u, std::memory_order_release);      // a hand-over computed for the old state would misapply
        queueWord.store (0, std::memory_order_release);
        repeatDone.store (0, std::memory_order_release);
        currentGroup.store (group, std::memory_order_release);
        requestRuntimeReset();
    }
    void requestRuntimeReset() noexcept { resetCounter.fetch_add (1, std::memory_order_release); }
    int  resetSerial() const noexcept { return resetCounter.load (std::memory_order_acquire); }

    /** MESSAGE THREAD, a group config edit: publishes `c` and hands the audio thread how to carry the live group
        over (applied atomically at the start of its next block, so an automatic advance can never be overwritten).
        remap[oldGroup] = the new index of the group holding the same tracks (-1 none); fallback = the live group to
        use when the remapped one is not an exclusive/step group; reset = membership or a mode changed: drop the
        queued change, restart the repeat counter and forget "let it finish" marks. Several edits before the audio
        thread looks are composed. */
    void applyConfig (const GroupsConfig& c, const std::array<int, MAX_GROUPS>& remap, int fallback, bool reset) noexcept
    {
        publish (c);
        uint32_t add = kPendingValid | (reset ? kPendingReset : 0u) | (uint32_t) (fallback + 1) << 16;
        for (int g = 0; g < MAX_GROUPS; ++g)
            add |= (uint32_t) (remap[(size_t) g] + 1) << (4 * g);
        uint32_t old = pendingWord.load (std::memory_order_acquire);
        for (;;)
        {
            uint32_t w = add;
            if (old & kPendingValid)                          // compose with an edit the audio thread has not seen yet
            {
                w = kPendingValid | ((old & kPendingReset) | (add & kPendingReset)) | (add & 0xF0000u);
                for (int g = 0; g < MAX_GROUPS; ++g)
                {
                    const int r1 = (int) ((old >> (4 * g)) & 0xFu) - 1;
                    const int r2 = r1 < 0 ? -1 : (int) ((add >> (4 * r1)) & 0xFu) - 1;
                    w |= (uint32_t) (r2 + 1) << (4 * g);
                }
            }
            if (pendingWord.compare_exchange_weak (old, w, std::memory_order_acq_rel))
                break;
        }
    }

    struct Pending { bool valid = false, reset = false; std::array<int, MAX_GROUPS> remap { -1, -1, -1, -1 }; int fallback = -1; };
    /** AUDIO THREAD: takes the pending config hand-over (call BEFORE config(): the config is published first). */
    Pending takePending() noexcept
    {
        Pending p;
        const uint32_t w = pendingWord.exchange (0u, std::memory_order_acq_rel);
        if (! (w & kPendingValid))
            return p;
        p.valid = true;
        p.reset = (w & kPendingReset) != 0;
        p.fallback = (int) ((w >> 16) & 0xFu) - 1;
        for (int g = 0; g < MAX_GROUPS; ++g)
            p.remap[(size_t) g] = (int) ((w >> (4 * g)) & 0xFu) - 1;
        return p;
    }
    void setCurrentFromAudio (int group, bool dropQueue) noexcept
    {
        if (dropQueue)
        {
            queueWord.store (0, std::memory_order_release);
            repeatDone.store (0, std::memory_order_release);
        }
        currentGroup.store (group, std::memory_order_release);
    }
    void reset() noexcept { setCurrent (-1); }

    // ---- audio thread
    uint32_t loadQueue() const noexcept { return queueWord.load (std::memory_order_acquire); }
    /** Consumes exactly the word that was read (false if the message thread changed/cancelled it meanwhile). */
    bool consumeQueue (uint32_t seen) noexcept
    {
        return queueWord.compare_exchange_strong (seen, 0u, std::memory_order_acq_rel);
    }
    void dropQueue (uint32_t seen) noexcept { consumeQueue (seen); }
    void setRepeatsDone (int n) noexcept { repeatDone.store (n, std::memory_order_release); }
    void applyChange (int newCurrent) noexcept
    {
        fromGroup.store (currentGroup.load (std::memory_order_relaxed), std::memory_order_relaxed);
        currentGroup.store (newCurrent, std::memory_order_release);
        repeatDone.store (0, std::memory_order_release);
        serial.fetch_add (1, std::memory_order_release);
    }

    // ---- queue word codec (public for tests): 0 = none, else 1 + target + 8 * (timing + 1)
    static uint32_t encode (int target, int timingOverride) noexcept
    {
        if (target < 0 || target > STOP_TARGET) return 0;
        return 1u + (uint32_t) target + 8u * (uint32_t) (std::clamp (timingOverride, TIMING_OWN, TIMING_RECORD_NOW) + 1);
    }
    static int decodeTarget (uint32_t w) noexcept { return w == 0 ? -1 : (int) ((w - 1u) & 7u); }
    static int decodeTiming (uint32_t w) noexcept { return w == 0 ? TIMING_OWN : (int) ((w - 1u) >> 3) - 1; }

private:
    std::atomic<uint64_t> packed { GroupsConfig::makeDefault().pack() };
    std::atomic<int>      currentGroup { -1 };
    std::atomic<uint32_t> queueWord { 0 };
    std::atomic<int>      repeatDone { 0 };
    std::atomic<int>      serial { 0 };
    std::atomic<int>      fromGroup { -1 };
    std::atomic<uint32_t> pendingWord { 0 };
    std::atomic<int>      resetCounter { 0 };
    static constexpr uint32_t kPendingValid = 1u << 31, kPendingReset = 1u << 30;
};

//==============================================================================
/** One thing to do inside a block, at sample `offset` from the block start. */
struct Event
{
    enum class Kind : uint8_t { Change, TrackStop, Reconcile };   // Reconcile: a config edit left tracks sounding outside the live group
    Kind    kind = Kind::Change;
    int64_t offset = 0;
    int     track = -1;          ///< TrackStop: the track that reached its own loop end
    int     fade = 0;            ///< TrackStop: micro fade in samples
    int     from = -1;           ///< Change: group left (-1 none)
    int     to = -1;             ///< Change: group entered (-1 = stopped, nothing live)
    bool    fromTop = false;     ///< Change: incoming tracks start from the top of their loop
    bool    automatic = false;   ///< Change: caused by the repeat counter (not a user request)
    ChangePlan cmd {};
};

constexpr int MAX_EVENTS = 8;
struct BlockPlan
{
    std::array<Event, MAX_EVENTS> ev {};
    int count = 0;
};

/** Audio-thread scheduler. Owns the "let it finish" marks; everything else lives in GroupControl. */
class GroupRuntime
{
public:
    void reset() noexcept { finishing = {}; zeroWrapTrack = -1; armedFade = { -1, -1, -1, -1 }; }   // -1: unknown, re-sent
    bool isFinishing (int t) const noexcept { return finishing[(size_t) t]; }

    /** Plans the events inside this block and commits the shared state (current/queued/repeat counter) for them.
        The caller executes the events in order via runBlockWithEvents(). */
    BlockPlan plan (GroupControl& ctl, const BlockCtx& ctx) noexcept
    {
        BlockPlan out;
        const int n = ctx.numSamples;
        const auto& tv = ctx.tracks;

        // Clear / session load / device restart: forget marks that may refer to reassigned tracks.
        if (const int rs = ctl.resetSerial(); rs != seenReset)
        {
            seenReset = rs;
            reset();
        }

        // A group config edit: carry the live group over atomically (pending is read BEFORE the config, which is
        // published first, so a seen hand-over always comes with its config).
        const auto pending = ctl.takePending();
        const auto cfg = ctl.config();
        if (pending.valid)
        {
            int cur0 = ctl.current();
            int nc = cur0 >= 0 ? pending.remap[(size_t) cur0] : -1;
            if (nc < 0 || ! cfg.inSet (nc))
                nc = (pending.fallback >= 0 && cfg.inSet (pending.fallback)) ? pending.fallback : -1;
            ctl.setCurrentFromAudio (nc, pending.reset);
            if (pending.reset)
                reset();
            ChangePlan stray {};
            bool any = false;
            for (int t = 0; t < MAX_TRACKS; ++t)
            {
                const int g = cfg.groupOf[(size_t) t];
                if (cfg.inSet (g) && g != nc && isSounding (tv[(size_t) t].state))
                {
                    stray[(size_t) t] = { TrackAction::FadeOut, msToSamples (ctx.sampleRate, DECLICK_MS) };
                    any = true;
                }
            }
            if (any)
            {
                Event e;
                e.kind = Event::Kind::Reconcile;
                e.cmd = stray;
                push (out, e);
            }
        }
        const uint32_t word = ctl.loadQueue();
        const int cur = ctl.current();

        // Drop "finishing" marks of tracks that are no longer sounding (stopped/cleared by the user).
        bool anyFinishing = false;
        for (int t = 0; t < MAX_TRACKS; ++t)
        {
            if (finishing[(size_t) t] && ! isSounding (tv[(size_t) t].state)) finishing[(size_t) t] = false;
            anyFinishing = anyFinishing || finishing[(size_t) t];
        }
        bool anyArmed = false;
        for (int t = 0; t < MAX_TRACKS; ++t) anyArmed = anyArmed || armedFade[(size_t) t] != 0;
        if (word == 0 && ! anyFinishing && ! anyArmed && (cur < 0 || ! cfg.isStep (cur)))
        {
            zeroWrapTrack = -1;      // nothing can happen in this block
            return out;       // (a Reconcile event, if any, is already in `out`)
        }

        const auto ft = makeFadeTimes (cfg, ctx.beatSamples, ctx.sampleRate);
        const ContentMask has = contentMask (cfg, tv);
        const int cycle = cur >= 0 ? cycleTrack (cfg, cur, tv) : -1;

        // ---- 1. a queued change (the user wins over everything automatic)
        bool haveChange = false;
        bool qValid = false;            // a queued change is pending (due now or later): outgoing tracks get a fade that ends at their wrap
        int64_t qOff = 0;
        int qTarget = -1;
        Event chg;
        bool quickCut = false;          // the change is a record press: outgoing = short cut, whatever the group says
        if (word != 0)
        {
            const int target = GroupControl::decodeTarget (word);
            int timing = GroupControl::decodeTiming (word);
            const bool isStop = target == STOP_TARGET;
            const bool valid = isStop ? true
                                      : (cfg.inSet (target) && target != cur && has[(size_t) target]);
            if (! valid)
            {
                ctl.dropQueue (word);                       // stale: layout changed, target emptied/cleared, already live
            }
            else
            {
                if (timing == TIMING_OWN)
                    timing = isStop ? (int) Timing::LoopEnd : (int) cfg.g[(size_t) target].timing;
                // An overdub in progress is allowed; the change waits for the end of the cycle so the layer commits.
                if (timing != (int) Timing::LoopEnd && timing != TIMING_MASTER_BOUNDARY && timing != TIMING_RECORD_NOW
                    && anyOutgoingOverdub (cfg, target, tv))
                    timing = (int) Timing::LoopEnd;
                const int64_t off = changeOffset (timing, ctx, cycle);
                quickCut = timing == TIMING_RECORD_NOW;
                qValid = true;
                qOff = off;
                qTarget = isStop ? -1 : target;
                if (off < n && ctl.consumeQueue (word))
                {
                    chg.kind = Event::Kind::Change;
                    chg.offset = off;
                    chg.to = isStop ? -1 : target;
                    chg.fromTop = timing == (int) Timing::LoopEnd || timing == TIMING_MASTER_BOUNDARY;   // Immediate / Next bar rejoin the master phase
                    haveChange = true;
                }
            }
        }

        // ---- 2. automatic advance / repeat counting (only when the live group is a Step).
        // Every cycle-track wrap inside the block is counted (loops shorter than a block wrap several times).
        if (cur >= 0 && cfg.isStep (cur) && cycle >= 0)
        {
            const auto& v = tv[(size_t) cycle];
            const int64_t len = v.length;
            const int64_t p = samplesSinceWrap (len, v.pos);
            const bool zeroOk = p == 0 && zeroWrapTrack == cycle;         // it wrapped exactly at the end of the last block
            int64_t w = zeroOk ? 0 : (p == 0 ? len : len - p);
            zeroWrapTrack = ((p + n) % len == 0) ? cycle : -1;
            const int rep = cfg.repeatCount (cur);
            const bool pendingReq = ctl.loadQueue() != 0 || haveChange;   // a manual request wins over the countdown
            int done = ctl.repeatsDone();
            bool counted = false;
            while (w < n && (! haveChange || w < chg.offset))
            {
                counted = true;
                done = std::min (done + 1, MAX_REPEAT_COUNT);
                if (cfg.advance == Advance::Auto && rep > 0 && done >= rep && ! pendingReq && ! anyRecordingOrArmed (cfg, cur, tv))
                {
                    const auto r = autoAdvance (cfg, cur, has);
                    if (r.kind == StepKind::Go && r.target == cur)
                        done = 0;                                        // back to the same step: just restart the count
                    else if (r.kind == StepKind::Go || r.kind == StepKind::StopSequence)
                    {
                        chg.kind = Event::Kind::Change;
                        chg.offset = w;
                        chg.to = r.kind == StepKind::Go ? r.target : -1;
                        chg.fromTop = true;
                        chg.automatic = true;
                        quickCut = false;
                        haveChange = true;
                        break;
                    }
                }
                w += len;
            }
            if (counted)
                ctl.setRepeatsDone (rep > 0 ? std::min (done, rep) : done);
        }
        else
            zeroWrapTrack = -1;

        // ---- 3. finish stops that happen BEFORE the change (or all of them when there is none)
        std::array<bool, MAX_TRACKS> stoppedBefore {};
        const int64_t changeAt = haveChange ? chg.offset : (int64_t) n;
        for (int t = 0; t < MAX_TRACKS; ++t)
        {
            if (! finishing[(size_t) t]) continue;
            const auto& v = tv[(size_t) t];
            const int64_t w = samplesToWrap (v.length, v.pos);
            if (w < n && (! haveChange || w < changeAt || (w == changeAt && cfg.groupOf[(size_t) t] != chg.to)))
            {
                Event e;
                e.kind = Event::Kind::TrackStop;
                e.offset = w;
                e.track = t;
                e.fade = ft.finish;
                if (! push (out, e)) break;
                finishing[(size_t) t] = false;
                stoppedBefore[(size_t) t] = true;
            }
        }

        // ---- 4. the change itself
        if (haveChange)
        {
            chg.from = cur;
            auto views = tv;
            for (int t = 0; t < MAX_TRACKS; ++t)
                if (stoppedBefore[(size_t) t]) views[(size_t) t].state = LoopState::Stopped;
            std::array<bool, MAX_TRACKS> atWrap {};
            for (int t = 0; t < MAX_TRACKS; ++t)
                atWrap[(size_t) t] = tv[(size_t) t].length > 0 && isSounding (tv[(size_t) t].state)
                                  && samplesSinceWrap (tv[(size_t) t].length, tv[(size_t) t].pos + chg.offset) == 0;
            auto ftc = ft;
            if (quickCut)
                ftc.declick = msToSamples (ctx.sampleRate, RECORD_CUT_MS);
            chg.cmd = planChange (cfg, chg.to, chg.fromTop, views, ftc, atWrap, quickCut);

            for (int t = 0; t < MAX_TRACKS; ++t)
            {
                const auto a = chg.cmd[(size_t) t].action;
                if (a == TrackAction::Resume || a == TrackAction::StartTop || a == TrackAction::StartRejoin)
                    finishing[(size_t) t] = false;                      // coming back into the live group: keep playing
                else if (a == TrackAction::FadeOut || a == TrackAction::CancelArm || a == TrackAction::StopNow)
                    finishing[(size_t) t] = false;
                else if (a == TrackAction::LetFinish)
                    finishing[(size_t) t] = true;
            }
            // The new group's cycle track starts at the top at chg.offset: if its first wrap lands exactly on the
            // end of this block, the next block must count it (it sees position 0).
            zeroWrapTrack = -1;
            if (chg.to >= 0 && cfg.isStep (chg.to))
            {
                int64_t bl = 0;
                for (int t = 0; t < MAX_TRACKS; ++t)
                    if (chg.cmd[(size_t) t].action == TrackAction::StartTop && tv[(size_t) t].length > bl)
                    {
                        bl = tv[(size_t) t].length;
                        if (chg.offset + bl == n) zeroWrapTrack = t;
                    }
            }

            for (int t = 0; t < MAX_TRACKS; ++t)
                if (chg.cmd[(size_t) t].action != TrackAction::None) armedFade[(size_t) t] = 0;   // the engine clears it on stop/resume
            ctl.applyChange (chg.to);
            if (! push (out, chg)) { /* cannot happen: at most 5 events */ }

            // LetFinish tracks: stop at their own next wrap at/after the change. Ones whose wrap passed within
            // `grace` before the change count as already finished.
            for (int t = 0; t < MAX_TRACKS; ++t)
            {
                if (! finishing[(size_t) t] || chg.cmd[(size_t) t].action != TrackAction::LetFinish) continue;
                const auto& v = tv[(size_t) t];
                const int64_t posAtChange = v.pos + chg.offset;
                const int64_t since = samplesSinceWrap (v.length, posAtChange);
                const int64_t rest = (since == 0 || since <= ctx.grace) ? 0 : v.length - since;
                const int64_t at = chg.offset + rest;
                if (at < n)
                {
                    Event e;
                    e.kind = Event::Kind::TrackStop;
                    e.offset = at;
                    e.track = t;
                    e.fade = ft.finish;
                    push (out, e);
                    finishing[(size_t) t] = false;
                }
            }
            // Old finishing tracks whose own wrap comes AFTER the change (and are not in the new live group).
            for (int t = 0; t < MAX_TRACKS; ++t)
            {
                if (! finishing[(size_t) t] || chg.cmd[(size_t) t].action == TrackAction::LetFinish) continue;
                const auto& v = tv[(size_t) t];
                const int64_t w = samplesToWrap (v.length, v.pos);
                if (w < n)
                {
                    Event e;
                    e.kind = Event::Kind::TrackStop;
                    e.offset = w;
                    e.track = t;
                    e.fade = ft.finish;
                    push (out, e);
                    finishing[(size_t) t] = false;
                }
            }
        }

        // ---- 5. fades that END at the wrap: tracks that will stop exactly at their loop end (Cut / Let it finish) get a
        // positional fade over their last samples, so nothing (not even an un-faded overdub layer) is cut in the middle.
        {
            std::array<int, MAX_TRACKS> want {};
            for (int t = 0; t < MAX_TRACKS; ++t)
            {
                const auto& v = tv[(size_t) t];
                const int g = cfg.groupOf[(size_t) t];
                if (finishing[(size_t) t] && isSounding (v.state))
                    want[(size_t) t] = ft.start;
                else if (qValid && ! haveChange && cfg.inSet (g) && g != qTarget && isSounding (v.state) && v.length > 0
                         && samplesSinceWrap (v.length, v.pos + qOff) == 0)
                {
                    const auto o = cfg.g[(size_t) g].outgoing;
                    if (o == Outgoing::Cut)            want[(size_t) t] = ft.declick;
                    else if (o == Outgoing::LetFinish) want[(size_t) t] = ft.start;
                }
            }
            ChangePlan arm {};
            bool any = false;
            for (int t = 0; t < MAX_TRACKS; ++t)
                if (want[(size_t) t] != armedFade[(size_t) t])
                {
                    arm[(size_t) t] = { TrackAction::ArmWrapFade, want[(size_t) t] };
                    armedFade[(size_t) t] = want[(size_t) t];
                    any = true;
                }
            if (any)
            {
                Event e;
                e.kind = Event::Kind::Reconcile;
                e.cmd = arm;
                push (out, e);
            }
        }

        sortEvents (out);
        return out;
    }

private:
    static bool anyOutgoingOverdub (const GroupsConfig& c, int target, const TrackViews& tv) noexcept
    {
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (tv[(size_t) t].state == LoopState::Overdubbing && c.inSet (c.groupOf[(size_t) t]) && c.groupOf[(size_t) t] != target)
                return true;
        return false;
    }
    // Auto-advance waits for a take in the live step: one being recorded, or one armed to start on the next
    // boundary (a record press during the count wins; advancing would cancel the arm and drop the press).
    static bool anyRecordingOrArmed (const GroupsConfig& c, int group, const TrackViews& tv) noexcept
    {
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (c.groupOf[(size_t) t] == group
                && (tv[(size_t) t].state == LoopState::Recording || tv[(size_t) t].state == LoopState::Armed))
                return true;
        return false;
    }
    static bool push (BlockPlan& p, const Event& e) noexcept
    {
        if (p.count >= MAX_EVENTS) return false;
        p.ev[(size_t) p.count++] = e;
        return true;
    }
    /** Stable insertion sort by offset; a Change precedes a TrackStop at the same offset. */
    static void sortEvents (BlockPlan& p) noexcept
    {
        for (int i = 1; i < p.count; ++i)
        {
            const Event e = p.ev[(size_t) i];
            int j = i - 1;
            while (j >= 0 && (p.ev[(size_t) j].offset > e.offset
                              || (p.ev[(size_t) j].offset == e.offset
                                  && p.ev[(size_t) j].kind == Event::Kind::TrackStop && e.kind == Event::Kind::Change)))
            {
                p.ev[(size_t) j + 1] = p.ev[(size_t) j];
                --j;
            }
            p.ev[(size_t) j + 1] = e;
        }
    }

    std::array<bool, MAX_TRACKS> finishing {};
    std::array<int, MAX_TRACKS> armedFade {};   ///< wrap-fade length last commanded per track (0 = none)
    int seenReset = 0;
    int zeroWrapTrack = -1;   ///< the cycle track that wraps exactly at the end of the previous block
};

//==============================================================================
// Block splitting.

/** Max output channels for which a block may be split around events. */
constexpr int MAX_SPLIT_CHANNELS = 32;

/** Runs one audio block with timed events. run(offset, count) mixes a sub-range; exec(i) applies event i.
    `offsets` must be ascending. Events at <= 0 (or too many channels to offset pointers safely) execute
    before any audio; otherwise: run up to the event, exec, continue. count == 0: a plain single run. */
template <class Run, class Exec>
void runBlockWithEvents (int numSamples, int numOutputChannels, const int64_t* offsets, int count, Run&& run, Exec&& exec)
{
    if (count <= 0)
    {
        run (0, numSamples);
        return;
    }
    if (numOutputChannels > MAX_SPLIT_CHANNELS)
    {
        for (int i = 0; i < count; ++i) exec (i);
        run (0, numSamples);
        return;
    }
    int pos = 0;
    for (int i = 0; i < count; ++i)
    {
        const int k = (int) std::clamp<int64_t> (offsets[i], 0, numSamples);
        if (k > pos)
        {
            run (pos, k - pos);
            pos = k;
        }
        exec (i);
    }
    if (pos < numSamples)
        run (pos, numSamples - pos);
}

//==============================================================================
// Plain-English summary of a group (Groups page). Pure.
std::string describeGroup (const GroupsConfig& c, int group);

} // namespace groups
