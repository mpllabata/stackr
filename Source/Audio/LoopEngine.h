#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include "TrackState.h"
#include "RcSync.h"
#include "Declick.h"
#include <atomic>
#include <limits>
#include <vector>

//==============================================================================
/**
    LoopState - The state machine states for LoopEngine.
*/
enum class LoopState : int
{
    Empty       = 0,
    Recording   = 1,
    Playing     = 2,
    Overdubbing = 3,
    Stopped     = 4,
    Armed       = 5   // record start queued for the next master-loop boundary (RC sync)
};

//==============================================================================
/** int64 shared between the message and audio threads with relaxed ordering (AUD-M4). Drop-in for a plain int64_t;
    publication of the values is ordered by the acquire/release `loopState` store/load, as for the TrackState fields.
    Not a read-modify-write atomic: each field still has one writer at a time (the state machine guarantees it). */
struct RelaxedInt64
{
    std::atomic<int64_t> v { 0 };
    operator int64_t() const noexcept { return v.load (std::memory_order_relaxed); }
    RelaxedInt64& operator= (const RelaxedInt64& o) noexcept { return *this = static_cast<int64_t> (o); }
    RelaxedInt64& operator= (int64_t x) noexcept { v.store (x, std::memory_order_relaxed); return *this; }
    RelaxedInt64& operator+= (int64_t x) noexcept { v.store (v.load (std::memory_order_relaxed) + x, std::memory_order_relaxed); return *this; }
};

//==============================================================================
/**
    LoopEngine - Core real-time loop engine for Miggy Loops.

    Manages audio recording, looped playback, additive overdub, and single-level
    undo/redo via a state machine. All audio processing runs inside the RT
    callback (processBlock) with zero allocations and zero locks (except
    SpinLock::ScopedTryLockType during buffer swap).

    Per-layer buffer snapshots (base recording + up to 1 overdub) are maintained
    for UI waveform rendering. These snapshots are ONLY accessed from the message
    thread -- never from processBlock.

    Thread safety:
      - processBlock() runs on the real-time audio thread: zero alloc, zero locks
        (SpinLock tryLock only -- never blocks).
      - All state transition methods (startRecording, stopRecordingAndPlay, etc.)
        run on the message thread only.
      - layerSnapshots is strictly message-thread-only.
*/
class LoopEngine
{
public:
    //==========================================================================
    explicit LoopEngine (TrackState& trackState);
    ~LoopEngine() = default;

    //==========================================================================
    // Called from AudioEngine::audioDeviceAboutToStart -- allocates buffers. keepLoopContent (AUD-M5): when the sample rate
    // and buffer capacity are unchanged and the track holds a finished loop, the content is KEPT (the track is parked Stopped
    // at 0) and only history/ghost/declick are re-prepared. Returns true when content was kept. Device stopped, msg thread.
    bool prepare (double sampleRate, bool keepLoopContent = false);

    // Called every audio callback -- processes numSamples from input,
    // writes to output, handles recording/playback/overdub based on state.
    // REAL-TIME SAFE: zero alloc, never blocks (SpinLock try-acquire only)
    void processBlock (const float* input, float* const* outputChannelData,
                       int numOutputChannels, int numSamples,
                       float inputGain, float playbackGain, float monitorGain,
                       const MasterTimeline& timeline = MasterTimeline{});

    //==========================================================================
    // --- State transitions (ALL called from message thread) ---
    void startRecording();          // EMPTY/STOPPED -> RECORDING
    void startRecordingWithLength (int64_t targetLength); // EMPTY/STOPPED -> RECORDING, with fixed loop length
    /** Queue a recording start for the next master-loop boundary (EMPTY -> ARMED -> RECORDING).
        The audio thread flips to Recording at the exact boundary sample (see RcSync.h).
        Use only when a master loop exists; otherwise call startRecording(). */
    void armRecordingAtBoundary (int64_t masterLength = 0);   // masterLength: the auto-close at the buffer limit lands on a whole multiple
    /** Instant variant (exclusive-group record press): EMPTY -> ARMED, but the audio thread starts at the press itself
        (plus the usual latency compensation) instead of waiting for a boundary; the loop's phase origin is the press clock.
        reanchor: the master clock may restart at this recording's start (the engine still refuses while drums run). */
    void armRecordingInstant (int64_t masterLength, bool reanchor);
    /** Count-in variant (M8, first loop in Set-tempo mode): EMPTY -> ARMED, but the track WAITS (holdArm)
        until AudioEngine starts the count-in and supplies the exact start sample via
        MasterTimeline::forcedStartIn. Call TempoControl::requestCountIn right after. */
    void armRecordingForCountIn();
    /** RECORDING -> PLAYING for a first loop on a tempo grid: length = a whole number of `unitSamples`
        (bars), rounded like later loops (quantizedMultiplier), at most maxUnits. The playhead continues
        from the exact recorded sample count (audio thread), so the loop stays on the grid. */
    void stopRecordingToGrid (int64_t unitSamples, int maxUnits);
    /** Call after stopRecordingToGrid() once the master length has been published (waveform snapshot). */
    void captureSnapshotAfterGridStop();
    /** ARMED -> EMPTY. Returns false if the audio thread already started recording. */
    bool cancelArm();
    /** RECORDING -> PLAYING (sets loop length). A take with nothing recorded returns to EMPTY (never a Playing length-0 track).
        captureSnapshot=false: the caller publishes the master length first and then calls captureSnapshotAfterGridStop() (AUD-L6). */
    void stopRecordingAndPlay (bool captureSnapshot = true);
    /** RECORDING -> PLAYING, snap to a multiple of masterLength. nearest: round to the NEAREST multiple (record handoff,
        where the press is the end of the take) instead of the usual "round up unless just past a multiple". */
    void stopRecordingQuantized (int64_t masterLength, int maxMultiplier = std::numeric_limits<int>::max(), bool nearest = false);

    /** Multiple of masterLength a recording of recordedSamples snaps to. A stop
        pressed a little late (overshoot < SNAP_DOWN_FRACTION of masterLength past
        a multiple) snaps back down; anything later rounds up. Clamped to
        [1, maxMultiplier]. Pure; exposed for tests. */
    static int64_t quantizedMultiplier (int64_t recordedSamples, int64_t masterLength, int maxMultiplier) noexcept;
    static constexpr double SNAP_DOWN_FRACTION = 0.25;
    // The four transitions below move ONLY from their documented source state (compare-exchange), so a stale click or
    // a race with the audio thread (Armed -> Recording) can never push a track into a state it was not in (AUD-M1).
    void startOverdub();            // PLAYING -> OVERDUBBING (snapshots undo buffer + layer)
    void stopOverdub();             // OVERDUBBING -> PLAYING
    void cancelOverdub();           // OVERDUBBING -> PLAYING, discarding the in-progress layer (restores pre-overdub loop, no redo)
    void stop();                    // ARMED -> EMPTY (cancel); PLAYING/OVERDUBBING -> STOPPED; any other state: no-op
    void resume();                  // STOPPED -> PLAYING (from current pos or start, based on setting); other states: no-op
    struct SaveSnapshot
    {
        std::vector<float> loop;      ///< loopBuf[0, length)
        std::vector<float> undo;      ///< undoBuf[0, length) when undo is available, else empty
        int64_t phaseOrigin = 0;      ///< RC-sync origin reduced modulo length
    };

    /** any -> EMPTY (resets everything including layer snapshots). `keep` (message thread): receives a copy of the finished loop
        (+ undo layer) taken AFTER the track is Empty and outside the spinlock, for ClearUndo. */
    void clear (SaveSnapshot* keep = nullptr);

    void undoOverdub();             // swap loopBuf with undoBuf, pop last layer snapshot, go to PLAYING
    void redoOverdub();             // swap loopBuf with redoBuf, restore layer snapshot, go to PLAYING

    //==========================================================================
    // Section switching (see Sections.h). AUDIO THREAD ONLY -- called by AudioEngine at the
    // master-loop boundary. Plain atomic stores + audio-owned fields: no alloc, no locks.
    /** Playing/Overdubbing -> linear fade-out over fadeSamples, then Stopped (an overdub in progress is
        ended first and punched out through the usual ramp). */
    void sectionFadeOutAndStop (int fadeSamples) noexcept;
    /** Stopped -> rejoin the master timeline with a fade-in; Playing but fading out -> fade back in. */
    void sectionResume (int fadeSamples) noexcept;
    /** Armed -> Empty (CAS only; leaves the message-thread-owned bookkeeping alone). */
    void sectionCancelArm() noexcept;
    /** Group change (M12): Stopped -> Playing from the TOP of the loop with a fade-in. `clock` is the master
        clock at this sample; the loop's phase origin becomes clock % length so a later rejoin stays consistent
        (0 when no timeline is running). A Playing track that is fading out just fades back in. */
    void sectionStartFromTop (int fadeSamples, int64_t clock, bool timelineActive) noexcept;
    /** Overdubbing -> Playing (the layer is committed up to this sample), no fade, keeps playing. */
    void sectionEndOverdub() noexcept;
    /** Stop right now with no fade (an overdub is ended first). Only for a track exactly at its loop end, where the
        seam fade already brought the tail to ~0, so nothing of the next pass is heard. */
    void sectionStopNow() noexcept;
    /** Arms (fadeSamples > 0) / disarms (0) a fade that ends exactly at the loop end: playback gain ramps from 1 to 0 over the
        last `fadeSamples` of the loop (positional, so it is correct whenever the stop lands on the wrap). */
    void sectionArmWrapFade (int fadeSamples) noexcept { wrapFade = fadeSamples > 0 ? fadeSamples : 0; }
    //==========================================================================
    // Session save/load (M6) -- MESSAGE THREAD ONLY. See docs/superpowers/specs/2026-10-24-sessions-design.md.
    /** Copies the loop (and undo layer) for saving. Buffers are copied under bufferSwapLock like
        undo/redo (the audio thread only tryLocks: it keeps playing, never blocks). Returns false if
        the track is Recording (loop not final); an Empty/Armed track yields an empty snapshot. */
    bool captureForSave (SaveSnapshot& out);
    /** Installs a loaded loop into an EMPTY track and leaves it Stopped at position 0 (resume rejoins
        the master timeline). `undo` may be null. Returns false (track untouched) if the track is not
        Empty, the length is 0 or exceeds the buffer. */
    bool installLoop (const float* loop, int64_t length, const float* undo, int64_t phaseOriginIn);
    /** Master-clock origin of this loop: index i plays at clock == origin + i (mod length). Read-only (tests, display). */
    int64_t getPhaseOrigin() const noexcept { return phaseOrigin.load (std::memory_order_relaxed); }
    /** Bumped on every message-thread change of the recorded content (record/overdub close,
        undo, redo, clear, install). Used for the "unsaved changes" signature. */
    uint32_t getContentRevision() const noexcept { return contentRevision; }
    int64_t getBufferCapacity() const noexcept { return (int64_t) loopBuf.getNumSamples(); }

    /** Message thread: refresh the overdub layer thumbnail after TrackState::overdubEndedByAudio. */
    void refreshOverdubSnapshot() { captureOverdubLayerSnapshot(); }

    //==========================================================================
    // Setting: stop behavior
    enum class StopBehavior { ResumeFromPosition, ResetToStart };
    void setStopBehavior (StopBehavior b) { stopBehavior = b; }

    //==========================================================================
    // Read-only accessors for UI (message thread)
    LoopState getState() const;
    const TrackState& getTrackState() const noexcept { return trackState; }
    const juce::AudioBuffer<float>& getLoopBuffer() const { return loopBuf; }
    int64_t getLoopLengthSamples() const { return loopLengthSamples; }
    double getCurrentSampleRate() const { return currentSampleRate; }

    // Per-layer snapshots for stacked waveform rendering (message thread only).
    // Index 0 = base recording. Index 1 = post-overdub (when present).
    // Maximum 2 entries (base + 1 overdub -- matches single-level undo depth).
    const std::vector<juce::AudioBuffer<float>>& getLayerSnapshots() const { return layerSnapshots; }

private:
    bool abortZeroLengthTake();   ///< loopLengthSamples == 0 at close: back to Empty, returns true (AUD-L3)
    void armRecordingWithMode (int64_t masterLength, int mode);   ///< TrackState::armMode
    //==========================================================================
    // RT-safe: mixes one playback pass over the current block, handling loop
    // wrap-around. Playing and Overdubbing share this exact chunking logic;
    // overdub is the only behavioral difference (it also writes into loopBuf).
    // Updates currentPlayPos and publishes trackState.playbackPos.
    // Precondition: 0 <= currentPlayPos < loopLengthSamples (violating this
    // could spin the wrap loop).
    void mixLoopSection (const float* input, float* const* outputChannelData,
                        int numOutputChannels, int numSamples,
                        float inputGain, float playbackGain, bool overdub,
                        bool canWriteLoop, float* loopWrite, const float* loopData);

    // RT-safe: adds input*monitorGain onto every output channel. Identical
    // across all four LoopState cases in processBlock, so it's called once
    // after the switch instead of duplicated per case.
    static void mixMonitorInput (const float* input, float* const* outputChannelData,
                                int numOutputChannels, int numSamples, float monitorGain);

    // Message-thread only. Captures loopBuf's current loopLengthSamples-length
    // prefix into layerSnapshots[0] (the base recording) and publishes layerCount.
    void captureBaseLayerSnapshot();

    // Message-thread only. Captures loopBuf's current loopLengthSamples-length
    // prefix into layerSnapshots[1] (the overdub layer, appended if absent) and
    // publishes layerCount.
    void captureOverdubLayerSnapshot();

    // RT-safe helpers for the Recording state / RC sync.
    void prepareRecording (int64_t targetLength);
    void recordInto (const float* input, int numSamples, float inputGain);
    void pushHistory (const float* input, int numSamples);
    void copyHistoryTail (int64_t count, float inputGain);

    TrackState& trackState;

    // Pre-allocated buffers (allocated in prepare(), never in processBlock)
    juce::AudioBuffer<float> loopBuf;    // The live loop (mono)
    juce::AudioBuffer<float> undoBuf;    // Pre-overdub snapshot
    juce::AudioBuffer<float> redoBuf;    // Post-undo snapshot for redo
    float* liveLoop = nullptr;           // loopBuf channel 0, cached in prepare(): the audio thread writes through this

    // Per-layer snapshots for UI waveform rendering (message thread only).
    // Index 0 = base recording. Index 1 = post-overdub (when present).
    // Max size: 2 (matches 1-level undo depth).
    // These buffers are NOT used in the RT callback -- only for UI rendering.
    std::vector<juce::AudioBuffer<float>> layerSnapshots;

    // SpinLock for undo/redo buffer swap (message thread holds lock during copy;
    // audio thread uses ScopedTryLockType -- never blocks)
    juce::SpinLock bufferSwapLock;

    RelaxedInt64 loopLengthSamples;   // AUD-M4: written by either thread (audio auto-close / message close), read by both
    RelaxedInt64 recordedSamples;
    // Message thread: recordedSamples as read when it closed the take (-1 = none). Published by the loopState
    // release store; the audio thread may record a little past it before it sees the close, and
    // applySeamFades() drops that overrun so the take ends (and is faded) exactly here.
    int64_t closedAt = -1;
    int64_t usedSamples = 0;          // message thread only
    RelaxedInt64 maxLoopSamples;

    // Audio thread owns currentPlayPos (plain int64_t, not atomic; the message thread never writes it - AUD-M4).
    // Message thread communicates position changes via pendingPlayPos/hasPendingPlayPos in TrackState.
    int64_t currentPlayPos = 0;

    double currentSampleRate = 44100.0;

    StopBehavior stopBehavior = StopBehavior::ResetToStart;

    // Click suppression (audio thread only): short fades at the loop seam when a
    // recording closes, and a ramped overdub gain so punch-in/out never steps.
    void applySeamFades();
    // Set (message thread) when a recording closes, cleared by whoever applies the seam
    // fades first: the audio thread's next block, or startOverdub() if the user overdubs
    // before that block ran (so the undo snapshot always includes the fades). Both paths
    // act under bufferSwapLock, so the fades are applied exactly once.
    std::atomic<bool> seamFadesPending { false };
    void mixOverdubInput (float* dest, const float* src, int numSamples,
                          float inputGain, float targetEnvelope);
    /** AUD-M3: mixOverdubInput into loop position `playPos - overdubShift` (mod length), split where that span wraps. */
    void mixOverdubShifted (float* loopWrite, int64_t playPos, const float* src, int numSamples,
                            float inputGain, float targetEnvelope);
    LoopState lastProcessedState = LoopState::Empty;
    int       declickSamples     = 240;
    DeclickGhost ghost;   // fades out what a stop/clear/undo/redo/cancel removes (see Declick.h)
    /** Message thread: snapshot the audio about to be removed, if a loop is sounding. True = publish() it afterwards. */
    bool captureGhostIfSounding();
    float     overdubEnvelope    = 0.0f;

    // Per-track output gain smoothing (AUD-L1, audio thread only): the gain handed to processBlock (volume x the
    // mute/solo contribution) ramps linearly from the previous block's value across the block, so a mute toggle or a
    // volume drag never steps. gainFrom/gainTo/gainBlock describe the ramp of the block being processed.
    float gainLast = 0.0f, gainFrom = 0.0f, gainTo = 0.0f;
    bool  gainKnown = false;      // false until the first block: that one snaps to its target (no fade-in from 0)
    int   gainBlock = 1;
    int64_t overdubShift = 0;     // AUD-M3: overdub write offset behind the playhead (round-trip latency), < loop length; LATCHED when an overdub starts
    bool    wasOverdubbing = false;

    // RC sync (audio thread only, except buffers allocated in prepare()).
    // history = raw input of the most recent blocks while Empty/Armed, so a press just
    // after a boundary can be backfilled. historyValid = how many of those samples are real.
    std::vector<float> history;
    int64_t historyWrite = 0;
    int64_t historyValid = 0;
    int     lastArmSerial = 0;
    int64_t armedBoundary = 0;     // nominal master boundary clock the pending start refers to
    std::atomic<int64_t> alignComp { 0 }; // count-in recording: latency compensation added to the first playhead
    bool    armedByCountIn = false; // audio thread: this arm's start comes from a count-in (not a master boundary)
    std::atomic<int64_t> phaseOrigin { 0 }; // (relaxed atomic: read by the message thread for session save)
    // loop index i plays at clock == phaseOrigin + i (mod length); 0 = free/master
    bool    syncedPhase   = false; // audio-thread view of 'this recording began via arm'
    int64_t armedStartIn  = 0;     // samples from current block start until recording begins
    uint32_t contentRevision = 0;    // message thread (see getContentRevision)
    bool    syncedRecording = false; // message thread: current/last recording began via arm

    // Section fade (audio thread only): playback gain ramps towards sectionTarget by sectionStep per sample.
    float sectionGain   = 1.0f;
    float sectionTarget = 1.0f;
    float sectionStep   = 0.0f;
    int   wrapFade      = 0;     ///< audio thread only: positional fade-out over the last N samples of the loop (0 = off)
    void finishSectionFadeIfDone() noexcept;

    static constexpr double MAX_LOOP_MINUTES = 5.0;
    static constexpr double DECLICK_MS       = 5.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LoopEngine)
};
