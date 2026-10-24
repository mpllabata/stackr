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
    Sections - track groups ("scenes"), pure and allocation-free.

    Tracks 0..3 are partitioned into ORDERED, CONTIGUOUS sections (a section is a
    run of adjacent rows). Each section is Switching (mutually exclusive with the
    other switching sections: exactly one is "current" and sounds) or Free (ignores
    switching entirely). Default = one Switching section holding every track, which
    behaves exactly like a looper without sections.

    Threading: SectionLayout is a value type edited on the message thread and
    published as ONE 32-bit atomic word (SectionControl::publish) that the audio
    thread decodes without locks. The queued switch lives in SectionControl too and
    executes in the audio callback on the master-loop boundary (see AudioEngine).
*/
namespace sections
{
constexpr int MAX_TRACKS   = 4;
constexpr int MAX_SECTIONS = 4;

enum class Mode : int { Switching = 0, Free = 1 };

/** Outgoing fade ("tail") choices, ms. Index 0 is the default short de-click fade. */
constexpr int NUM_TAILS = 3;
constexpr int TAIL_MS[NUM_TAILS] = { 30, 100, 250 };

//==============================================================================
struct SectionLayout
{
    int count = 1;
    std::array<int, MAX_TRACKS>   sectionOf {};            ///< monotone, starts at 0, steps of 0/1
    std::array<Mode, MAX_SECTIONS> mode {};                ///< per section (Switching by default)
    std::array<int, MAX_SECTIONS>  tail {};                ///< per section index into TAIL_MS

    int numSections() const noexcept { return count; }
    int sectionForTrack (int t) const noexcept { return sectionOf[(size_t) std::clamp (t, 0, MAX_TRACKS - 1)]; }
    bool isSwitching (int s) const noexcept { return s >= 0 && s < count && mode[(size_t) s] == Mode::Switching; }
    int tailMs (int s) const noexcept { return TAIL_MS[std::clamp (tail[(size_t) std::clamp (s, 0, MAX_SECTIONS - 1)], 0, NUM_TAILS - 1)]; }

    int trackMask (int s) const noexcept
    {
        int m = 0;
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (sectionOf[(size_t) t] == s) m |= 1 << t;
        return m;
    }
    int firstTrack (int s) const noexcept
    {
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (sectionOf[(size_t) t] == s) return t;
        return 0;
    }
    bool hasDividerAfter (int t) const noexcept { return t >= 0 && t < MAX_TRACKS - 1 && sectionOf[(size_t) t] != sectionOf[(size_t) t + 1]; }

    bool operator== (const SectionLayout& o) const noexcept
    {
        if (count != o.count || sectionOf != o.sectionOf) return false;
        for (int s = 0; s < count; ++s)
            if (mode[(size_t) s] != o.mode[(size_t) s] || tail[(size_t) s] != o.tail[(size_t) s]) return false;
        return true;
    }
    bool operator!= (const SectionLayout& o) const noexcept { return ! (*this == o); }

    //----------------------------------------------------------------------
    static SectionLayout makeDefault() noexcept { return {}; }

    /** Insert a divider between track t and t+1 (the section splits; the new lower
        section inherits mode/tail). Returns false if there already is one / no room. */
    bool addDivider (int t) noexcept
    {
        if (t < 0 || t >= MAX_TRACKS - 1 || hasDividerAfter (t) || count >= MAX_SECTIONS)
            return false;
        const int s = sectionOf[(size_t) t];
        for (int i = MAX_TRACKS - 1; i > t; --i)
            ++sectionOf[(size_t) i];
        for (int i = MAX_SECTIONS - 1; i > s + 1; --i)
        {
            mode[(size_t) i] = mode[(size_t) i - 1];
            tail[(size_t) i] = tail[(size_t) i - 1];
        }
        mode[(size_t) s + 1] = mode[(size_t) s];
        tail[(size_t) s + 1] = tail[(size_t) s];
        ++count;
        return true;
    }

    /** Remove the divider between track t and t+1 (the two sections merge; the upper
        section's mode/tail win). */
    bool removeDivider (int t, bool keepLower = false) noexcept
    {
        if (! hasDividerAfter (t))
            return false;
        const int s = sectionOf[(size_t) t];
        if (keepLower)
        {
            mode[(size_t) s] = mode[(size_t) s + 1];
            tail[(size_t) s] = tail[(size_t) s + 1];
        }
        for (int i = t + 1; i < MAX_TRACKS; ++i)
            --sectionOf[(size_t) i];
        for (int i = s + 1; i < MAX_SECTIONS - 1; ++i)
        {
            mode[(size_t) i] = mode[(size_t) i + 1];
            tail[(size_t) i] = tail[(size_t) i + 1];
        }
        mode[MAX_SECTIONS - 1] = Mode::Switching;
        tail[MAX_SECTIONS - 1] = 0;
        --count;
        return true;
    }

    /** Drag-to-split: row `t` dragged DOWN past its block's lower edge.
        - divider below it: the row leaves its section and joins the one below;
        - otherwise: the row (and any rows under it in its block) split off into a new
          section below. Returns true if the layout changed. */
    bool dragRowDown (int t) noexcept
    {
        if (t < 0 || t >= MAX_TRACKS) return false;
        if (hasDividerAfter (t))
        {
            // row t moves into the next section
            if (t > 0 && ! hasDividerAfter (t - 1) && ! addDivider (t - 1))   // detach from its old section
                return false;
            return removeDivider (t, /*keepLower*/ true);
        }
        if (t == 0 || hasDividerAfter (t - 1)) return false;   // already first in its block
        return addDivider (t - 1);
    }

    /** Drag-to-merge: row `t` dragged UP past the divider above it joins the section above. */
    bool dragRowUp (int t) noexcept
    {
        if (t <= 0 || t >= MAX_TRACKS || ! hasDividerAfter (t - 1)) return false;
        if (t < MAX_TRACKS - 1 && ! hasDividerAfter (t))
            addDivider (t);                                    // keep the rest of its old block together
        return removeDivider (t - 1);
    }

    //----------------------------------------------------------------------
    // Lock-free publication: one 32-bit word.
    //   bits 0-2 count | 3-6 free flags | 7-14 tail (2 bits each) | 15-30 masks (4 bits each)
    uint32_t pack() const noexcept
    {
        uint32_t w = (uint32_t) count & 7u;
        for (int s = 0; s < MAX_SECTIONS; ++s)
        {
            if (mode[(size_t) s] == Mode::Free) w |= 1u << (3 + s);
            w |= (uint32_t) (tail[(size_t) s] & 3) << (7 + 2 * s);
            w |= (uint32_t) (trackMask (s) & 15) << (15 + 4 * s);
        }
        return w;
    }

    /** Never fails: a corrupt word decodes to the default layout. */
    static SectionLayout unpack (uint32_t w) noexcept
    {
        SectionLayout l;
        const int n = (int) (w & 7u);
        if (n < 1 || n > MAX_SECTIONS) return l;
        for (int s = 0; s < n; ++s)
        {
            const int mask = (int) ((w >> (15 + 4 * s)) & 15u);
            if (mask == 0) return makeDefault();
            for (int t = 0; t < MAX_TRACKS; ++t)
                if (mask & (1 << t)) l.sectionOf[(size_t) t] = s;
            l.mode[(size_t) s] = ((w >> (3 + s)) & 1u) ? Mode::Free : Mode::Switching;
            l.tail[(size_t) s] = std::min ((int) ((w >> (7 + 2 * s)) & 3u), NUM_TAILS - 1);
        }
        l.count = n;
        return l.isValid() ? l : makeDefault();
    }

    /** Sections must be contiguous, ordered, cover all tracks. */
    bool isValid() const noexcept
    {
        if (count < 1 || count > MAX_SECTIONS || sectionOf[0] != 0) return false;
        for (int t = 1; t < MAX_TRACKS; ++t)
        {
            const int d = sectionOf[(size_t) t] - sectionOf[(size_t) t - 1];
            if (d != 0 && d != 1) return false;
        }
        return sectionOf[MAX_TRACKS - 1] == count - 1;
    }

    // JSON persistence (Sections.cpp). fromJson never throws; nullopt on anything malformed.
    std::string toJson() const;
    static bool fromJson (const std::string& text, SectionLayout& out);
};

//==============================================================================
// Switch execution plan (pure; the audio thread applies it).

enum class TrackAction : uint8_t
{
    None,
    FadeOut,     ///< playing/overdubbing in an outgoing section: fade, then stop
    Resume,      ///< stopped (or fading out) in the incoming section: fade in / continue
    CancelArm    ///< armed record start in an outgoing section: drop it
};

using TrackStates = std::array<LoopState, MAX_TRACKS>;
using SwitchPlan  = std::array<TrackAction, MAX_TRACKS>;

inline SwitchPlan planSwitch (const SectionLayout& l, int target, const TrackStates& st) noexcept
{
    SwitchPlan p {};
    if (! l.isSwitching (target))
        return p;
    for (int t = 0; t < MAX_TRACKS; ++t)
    {
        const int s = l.sectionForTrack (t);
        const auto state = st[(size_t) t];
        if (s == target)
        {
            if (state == LoopState::Stopped || state == LoopState::Playing)
                p[(size_t) t] = TrackAction::Resume;
        }
        else if (l.isSwitching (s))
        {
            if (state == LoopState::Playing || state == LoopState::Overdubbing)
                p[(size_t) t] = TrackAction::FadeOut;
            else if (state == LoopState::Armed)
                p[(size_t) t] = TrackAction::CancelArm;
        }
    }
    return p;
}

/** Samples from the start of the block at which a queued switch executes.
    No master / nothing running: now (0). A press within GRACE after a boundary lands
    on that boundary (now), like a queued record start. Otherwise the next boundary.
    The caller executes it only if the result is < numSamples (else asks again next block). */
inline int64_t planSwitchOffset (const MasterTimeline& tl, int64_t grace) noexcept
{
    if (! tl.isActive() || ! tl.running)
        return 0;
    const auto phase = rcsync::phaseOf (tl.clock, tl.masterLength);
    if (phase > 0 && phase <= grace)
        return 0;
    return rcsync::samplesToNextBoundary (tl.clock, tl.masterLength);
}

/** Max output channels for which a block may be split around a switch. */
constexpr int MAX_SPLIT_CHANNELS = 32;

/** Runs one audio block with a due switch. run(offset, count) mixes a sub-range; exec() applies the switch.
    switchAt == 0 (or too many channels to offset pointers safely): exec first, then one full run.
    Otherwise: run [0,switchAt), exec, run [switchAt,n). target < 0: plain single run. */
template <class Run, class Exec>
void runBlockWithSwitch (int numSamples, int numOutputChannels, int target, int64_t switchAt, Run&& run, Exec&& exec)
{
    if (target < 0)
    {
        run (0, numSamples);
        return;
    }
    if (switchAt <= 0 || switchAt >= numSamples || numOutputChannels > MAX_SPLIT_CHANNELS)
    {
        exec();
        run (0, numSamples);
        return;
    }
    const int k = static_cast<int> (switchAt);
    run (0, k);
    exec();
    run (k, numSamples - k);
}

inline int fadeSamples (int tailMs, double sampleRate) noexcept
{
    return std::max (1, (int) (sampleRate * (double) tailMs / 1000.0));
}

//==============================================================================
// What a track press / pedal action should do about sections (message thread).

enum class PressPlan
{
    Proceed,                 ///< no section involvement: do the normal action
    QueueThenProceed,        ///< queue a switch to the track's section AND do the normal action (Empty -> record)
    QueueOnly,               ///< queue a switch; the switch itself will start the track
    CancelQueueThenProceed,  ///< drop the pending switch, then the normal action
    CancelQueueOnly,         ///< toggle the pending switch off; no track action
    Refuse                   ///< a recording is in progress in the outgoing section: ignore (stage-safe)
};

inline PressPlan planPress (const SectionLayout& l, int track, LoopState state,
                            int current, int queued, bool outgoingRecording) noexcept
{
    const int s = l.sectionForTrack (track);
    if (! l.isSwitching (s))
        return PressPlan::Proceed;

    if (s == current)
        return queued >= 0 ? PressPlan::CancelQueueThenProceed : PressPlan::Proceed;

    if (outgoingRecording)
        return PressPlan::Refuse;

    if (queued == s)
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
}

/** Next switching section after `from` (cyclic); -1 if there is no other switching section. */
inline int nextSwitchingSection (const SectionLayout& l, int from) noexcept
{
    for (int i = 1; i <= l.count; ++i)
    {
        const int s = (from + i) % l.count;
        if (s != from && l.isSwitching (s))
            return s;
    }
    return -1;
}

//==============================================================================
/** Shared (message <-> audio) section state. */
class SectionControl
{
public:
    void publish (const SectionLayout& l) noexcept { packed.store (l.pack(), std::memory_order_release); }
    SectionLayout layout() const noexcept { return SectionLayout::unpack (packed.load (std::memory_order_acquire)); }

    int current() const noexcept { return currentSection.load (std::memory_order_acquire); }
    int queued()  const noexcept { return queuedSection.load (std::memory_order_acquire); }

    void requestSwitch (int s) noexcept { queuedSection.store (s, std::memory_order_release); }
    void cancelSwitch() noexcept        { queuedSection.store (-1, std::memory_order_release); }
    /** Message thread, layout edits / init: set the current section and drop any queue. */
    void setCurrent (int s) noexcept    { queuedSection.store (-1, std::memory_order_release); currentSection.store (s, std::memory_order_release); }
    void reset() noexcept               { setCurrent (0); }

    /** AUDIO THREAD. If a queued switch is due inside this block, consumes it, makes it
        current and returns its target, with `offset` = sample index within the block.
        Returns -1 otherwise (nothing queued / not due yet / stale target). */
    int takeDue (const MasterTimeline& tl, int64_t grace, int numSamples, int64_t& offset) noexcept
    {
        int q = queuedSection.load (std::memory_order_acquire);
        if (q < 0)
            return -1;

        if (! layout().isSwitching (q))                       // layout changed under the request
        {
            queuedSection.compare_exchange_strong (q, -1, std::memory_order_acq_rel);
            return -1;
        }

        offset = planSwitchOffset (tl, grace);
        if (offset >= numSamples)
            return -1;

        if (! queuedSection.compare_exchange_strong (q, -1, std::memory_order_acq_rel))
            return -1;                                        // cancelled / re-queued meanwhile
        currentSection.store (q, std::memory_order_release);
        return q;
    }

private:
    std::atomic<uint32_t> packed { SectionLayout::makeDefault().pack() };
    std::atomic<int> currentSection { 0 };
    std::atomic<int> queuedSection  { -1 };
};
} // namespace sections
