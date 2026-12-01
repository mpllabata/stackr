#pragma once

#include "DrumBus.h"
#include "DrumPlayer.h"
#include "DrumSettings.h"
#include "DrumSampler.h"
#include "DrumInstrument.h"

#include <atomic>
#include <vector>

namespace drums
{
/** When a Start request takes effect (see DrumEngine::prepareBlock). */
enum class StartKind : int
{
    Immediate = 0,    ///< now, bar phase 0 (free running)
    AtBoundary = 1,   ///< on the next bar line of the loop lattice (or now when there is no lattice)
    AtLoopStart = 2   ///< when the first loop starts recording (lattice position 0); waits (armed) until then
};

//==============================================================================
/**
    DrumControl -- atomics between the message thread and the drum engine (audio thread).
    Commands are serial counters: the audio thread acts when a counter changed (parameters are written
    first, the serial is bumped with release).
*/
struct DrumControl
{
    // message -> audio
    std::atomic<float> level { 0.7f };            ///< 0..1 master level
    std::atomic<float> room { -1.0f };            ///< drum bus macros, 0..1; negative = the kit's own preset
    std::atomic<float> punch { -1.0f };
    std::atomic<float> tone { -1.0f };            ///< 0 dark .. 1 bright
    std::atomic<float> humanise { DEFAULT_HUMANISE };   ///< 0..1 random per-hit velocity / timing
    std::atomic<bool> busBypass { false };        ///< tests / diagnostics: skip the drum bus (level + soft clip only)
    std::atomic<int> startKind { 0 };
    std::atomic<int> startSerial { 0 };
    std::atomic<int> stopSerial { 0 };
    std::atomic<int> fillSerial { 0 };            ///< each bump = "play a fill at the next bar"
    std::atomic<int> fillEvery { 0 };             ///< 0 = only on request, else every N bars
    std::atomic<int> cancelArmSerial { 0 };       ///< drop a waiting start (cancelled count-in / recording, clear all)
    std::atomic<int> previewSerial { 0 };
    std::atomic<int> previewOn { 0 };
    std::atomic<int64_t> previewBarSamples { 0 }; ///< preview tempo (set before previewSerial)
    std::atomic<bool> useInstrument { false };    ///< which drum SOURCE the hits go to: false = built-in sampler, true = hosted plugin
    std::atomic<int> testHit { 0 };               ///< (serial << 8) | note: play one hit now (note-map test / role click)
    std::atomic<bool> stopAtLoopStart { false };  ///< "count-in only": stop the drums when the first loop starts (cleared by the engine)

    // audio -> message (relaxed)
    std::atomic<bool> running { false };
    std::atomic<bool> armed { false };            ///< a Start is waiting for its moment
    std::atomic<bool> fillPlaying { false };
    std::atomic<int64_t> pos { -1 };              ///< position at the end of the last block (-1 = stopped)
    std::atomic<int64_t> barSamples { 0 };        ///< length of a groove bar in samples (for pos)
    std::atomic<bool> previewRunning { false };
    std::atomic<int64_t> previewPos { -1 };
    std::atomic<int64_t> previewBar { 0 };
    std::atomic<int> voices { 0 };

    void requestStart (StartKind k) noexcept
    {
        startKind.store ((int) k, std::memory_order_relaxed);
        startSerial.fetch_add (1, std::memory_order_release);
    }
    void requestStop() noexcept { stopSerial.fetch_add (1, std::memory_order_release); }
    void requestCancelArm() noexcept { cancelArmSerial.fetch_add (1, std::memory_order_release); }
    void requestFill() noexcept { fillSerial.fetch_add (1, std::memory_order_release); }
    void startPreview (int64_t barSamplesForPreview) noexcept
    {
        previewBarSamples.store (barSamplesForPreview, std::memory_order_relaxed);
        previewOn.store (1, std::memory_order_relaxed);
        previewSerial.fetch_add (1, std::memory_order_release);
    }
    void stopPreview() noexcept
    {
        previewOn.store (0, std::memory_order_relaxed);
        previewSerial.fetch_add (1, std::memory_order_release);
    }
};

/** How a first-loop record press arms the drums (shared by MainComponent via DrumController and the virtual-gig mirror).
    drumsDrive: the drums take part in this recording. countInBars: bars of count-in to use (0 = start on the press,
    -1 = leave the configured count-in alone). Call BEFORE arming / starting the recording. */
struct RecordPlan
{
    bool drumsDrive = false;
    int countInBars = -1;
};

inline RecordPlan planFirstLoop (DrumControl& ctl, StartMode mode, bool countInOnly, bool drumsRunning, int configuredCountInBars)
{
    RecordPlan plan;
    plan.drumsDrive = true;
    if (drumsRunning)
    {
        plan.countInBars = 1;           // the running drums ARE the count-in (the engine waits for their downbeat)
        return plan;
    }
    switch (mode)
    {
        case StartMode::AfterCountIn:
            plan.countInBars = configuredCountInBars > 1 ? configuredCountInBars : 1;
            ctl.stopAtLoopStart.store (countInOnly);
            ctl.requestStart (StartKind::AtBoundary);
            break;
        case StartMode::WithFirstLoop:
            plan.countInBars = configuredCountInBars;   // clicks count in, the drums come in with the loop
            ctl.requestStart (StartKind::AtLoopStart);
            break;
        case StartMode::OnPedal:
            plan.drumsDrive = false;                    // untouched flow: the drummer is started by hand
            break;
    }
    return plan;
}

/** What the engine needs to know about the loop lattice for one block. */
struct BlockInfo
{
    int64_t barSamples = 0;       ///< bar length of the published tempo grid (0 = no grid)
    int beatsPerBar = 4;          ///< the grid's beats per bar
    bool latticeValid = false;    ///< the loops define the position of sample 0 (count-in, master, first loop)
    int64_t latticeBase = 0;      ///< that position (negative during a count-in)
    bool silent = false;          ///< e.g. latency measurement in progress: render nothing
};

//==============================================================================
/**
    DrumEngine -- sampler + the song's pattern player + the browser's preview player, driven by the
    tempo grid. Owned by AudioEngine; output only (drums are ADDED to the output after every track has
    consumed the input, so they can never be recorded into a loop).

    Audio thread: prepareBlock() (once per block, commands + start timing + lattice follow), then render().
    Message thread: control(), publishGroove/publishPreview/publishKit, collectGarbage().
*/
class DrumEngine
{
public:
    DrumControl& control() noexcept { return ctl; }
    DrumSampler& sampler() noexcept { return sampler_; }
    DrumBus& bus() noexcept { return bus_; }
    InstrumentSource& instrument() noexcept { return instrument_; }

    // message thread
    void publishGroove (std::unique_ptr<Groove> g) { grooves.publish (std::move (g)); }
    void publishPreview (std::unique_ptr<Groove> g) { previews.publish (std::move (g)); }
    void publishKit (std::unique_ptr<Kit> k) { sampler_.publishKit (std::move (k)); }
    void collectGarbage()
    {
        grooves.collect();
        previews.collect();
        sampler_.collectGarbage();
        instrument_.collectGarbage();
    }

    /** Device start (not on the audio thread). Allocates the bus scratch (maxBlock samples). */
    void prepare (double sampleRate, int maxBlock = 16384, int deviceBlock = 512);

    /** Message thread: play one Stackr note through the active source right now (note-map test hits). */
    void playTestHit (int stackrNote) noexcept
    {
        const int serial = (ctl.testHit.load (std::memory_order_relaxed) >> 8) + 1;
        ctl.testHit.store ((serial << 8) | (stackrNote & 127), std::memory_order_release);
    }

    /** Audio thread: a count-in / first-loop recording was cancelled -> forget any waiting start. */
    void cancelWaiting() noexcept
    {
        waiting = false;
        ctl.stopAtLoopStart.store (false, std::memory_order_relaxed);
    }

    // audio thread ----------------------------------------------------------
    void prepareBlock (const BlockInfo& info, int numSamples) noexcept;
    /** Adds the drums into out[0..nCh) (L/R; mono output gets L only). */
    void render (float* const* out, int nCh, int numSamples) noexcept;
    void applyBusSettings (float level) noexcept;

    /** AUD-L11: what is added to the output for one bus sample. DrumBus::process already soft-clips (so a processed
        sample passes through untouched, not clipped a second time); bypass skips the bus and needs its own single clip. */
    static float busToOutput (float busSample, bool busBypassed) noexcept
    {
        return busBypassed ? DrumBus::softClip (busSample) : busSample;
    }

    bool isRunning() const noexcept { return main.isRunning(); }
    /** Samples until the next downbeat of the song's drums (0 when not running). */
    int64_t samplesToNextBar() const noexcept
    {
        if (! main.isRunning())
            return 0;
        const int64_t bar = grooveBar;
        return bar > 0 ? bar - floorModBar (mainPos(), bar) : 0;
    }
    /** Position (samples) of sample 0 of the block just prepared (negative when the drums start later in this
        block), INT64_MIN when not running. */
    int64_t positionNow() const noexcept
    {
        if (! main.isRunning())
            return INT64_MIN;
        return startOffset > 0 ? -(int64_t) startOffset : mainPos();
    }
    int64_t grooveBarSamples() const noexcept { return grooveBar; }

private:
    /** The drum SOURCE switch: hits go to the hosted instrument or to the built-in sampler (both feed the same bus). */
    struct SourceSink final : TriggerSink
    {
        DrumSampler* sampler = nullptr;
        InstrumentSource* instrument = nullptr;
        bool usePlugin = false;
        bool humanise = true;     ///< off for the first bar after a start / count-in, previews and test hits
        void trigger (int offset, int note, int velocity) noexcept override
        {
            if (usePlugin) instrument->noteOn (note, velocity, offset);
            else sampler->noteOn (note, velocity, offset, humanise);
        }
    };
    /** Collapses every hit onto one sample (the first `latency` samples of a start, which can't be sent early). */
    /** Drops the hits of the first `cutoff` samples of a block (a latency decrease replays a window already sent). */
    struct MuteSink final : TriggerSink
    {
        TriggerSink* inner = nullptr;
        int cutoff = 0;
        void trigger (int offset, int note, int velocity) noexcept override
        {
            if (offset >= cutoff)
                inner->trigger (offset, note, velocity);
        }
    };
    struct ClampSink final : TriggerSink
    {
        TriggerSink* inner = nullptr;
        int at = 0;
        void trigger (int, int note, int velocity) noexcept override { inner->trigger (at, note, velocity); }
    };
    static int64_t floorModBar (int64_t a, int64_t b) noexcept { const int64_t r = a % b; return r < 0 ? r + b : r; }
    /** The song player runs `mainAhead` samples ahead of real time when the plugin's latency is compensated. */
    int64_t mainPos() const noexcept { return main.position() - mainAhead; }
    struct NullSink final : TriggerSink
    {
        void trigger (int, int, int) noexcept override {}
    };

    DrumControl ctl;
    DrumSampler sampler_;
    DrumBus bus_;           ///< the drum mix: processes whatever drum source is summed into busL / busR
    InstrumentSource instrument_;
    RtHandoff<Groove> grooves, previews;
    DrumPatternPlayer main, preview;
    SourceSink sink;
    ClampSink clampSink;
    MuteSink muteSink;
    NullSink nullSink;

    // audio-thread state
    int seenStart = 0, seenStop = 0, seenFill = 0, seenPreview = 0, seenCancel = 0;
    bool previewWanted = false;     ///< a preview start waiting for its groove to be adopted
    bool latticeSeen = false;
    int64_t latticeBaseSeen = 0;
    bool prevLatticeValid = false;
    int64_t prevLatticeBase = 0;
    std::vector<float> busL, busR;  ///< drum bus scratch (limited before it is added to the output)
    bool waiting = false;
    StartKind waitKind = StartKind::Immediate;
    int startOffset = -1;           ///< >= 0: the song's drums start at this sample of the block being rendered (musical start)
    int renderBegin = 0;            ///< where the player really begins in this block (earlier than startOffset by the plugin latency)
    int64_t grooveBar = 0;          ///< bar length of the song groove (samples)
    int64_t previewBar = 0;
    bool silent = false;
    bool previewActive = false;
    // Plugin latency compensation: the player is run `*Ahead` samples early so the hit reaches the plugin that much
    // before its grid time (plugin latency L: the sound then lands exactly on the grid).
    bool usePlugin = false;
    bool wasPlugin = false;
    int effLatency = 0;
    int mainAhead = 0, previewAhead = 0;
    int primeMain = 0, primePreview = 0;            ///< samples the player must still run ahead (start / latency increase): their hits go out at once
    int muteMain = 0, mutePreview = 0;              ///< samples of replayed (already sent) hits to drop after a latency decrease
    int fillReplay = 0;                             ///< a fill promoted onto the bar being played: replay its first `n` samples
    int seenTest = 0;
    int testNote = -1;
    int deviceBlock_ = 512;
};
} // namespace drums
