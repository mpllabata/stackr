#include "../Source/Audio/LoopEngine.h"
#include "../Source/Audio/ClearUndo.h"
#include "../Source/Audio/ThumbnailFeed.h"
#include "../Source/Audio/SampleSanitize.h"
#include "../Source/Audio/OutputSafety.h"
#include "../Source/Audio/RcSync.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace
{
bool nearlyEqual (float a, float b, float eps = 1e-6f)
{
    return std::fabs (a - b) <= eps;
}

// Two-channel output buffer helper: owns storage, exposes float* const* for processBlock.
struct StereoOutput
{
    explicit StereoOutput (int numSamples)
        : left (static_cast<size_t> (numSamples), 0.0f),
          right (static_cast<size_t> (numSamples), 0.0f)
    {
        ptrs[0] = left.data();
        ptrs[1] = right.data();
    }

    void fill (float value)
    {
        std::fill (left.begin(), left.end(), value);
        std::fill (right.begin(), right.end(), value);
    }

    std::vector<float> left, right;
    float* ptrs[2];
};

// Overdub input is ramped in over DECLICK_MS (5 ms = 240 samples @ 48k) on
// punch-in. Tests that check exact overdub sums first settle the ramp by
// running one declick period of silence through the engine (240 is a multiple
// of the 4-sample test loops, so the play position returns to 0).
void settleOverdubRamp (LoopEngine& engine)
{
    std::vector<float> silence (240, 0.0f);
    StereoOutput scratch (240);
    engine.processBlock (silence.data(), scratch.ptrs, 2, 240, 1.0f, 1.0f, 0.0f);
}
}

int main()
{
    // ---- Record then play back: exact sample values round-trip. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        std::vector<float> input = { 0.1f, 0.2f, 0.3f, 0.4f };
        StereoOutput out (4);
        engine.processBlock (input.data(), out.ptrs, 2, 4, /*inputGain*/1.0f, /*playbackGain*/1.0f, /*monitorGain*/0.0f);

        // Recording writes into loopBuf but does not touch output (monitorGain 0).
        for (int i = 0; i < 4; ++i)
        {
            assert (nearlyEqual (out.left[(size_t) i], 0.0f));
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, i), input[(size_t) i]));
        }

        engine.stopRecordingAndPlay();
        assert (engine.getState() == LoopState::Playing);
        assert (engine.getLoopLengthSamples() == 4);

        StereoOutput playOut (4);
        engine.processBlock (nullptr, playOut.ptrs, 2, 4, 1.0f, /*playbackGain*/1.0f, 0.0f);
        for (int i = 0; i < 4; ++i)
        {
            assert (nearlyEqual (playOut.left[(size_t) i], input[(size_t) i]));
            assert (nearlyEqual (playOut.right[(size_t) i], input[(size_t) i]));
        }
    }

    // ---- Playback wrap-around within a single block. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        std::vector<float> input = { 1.0f, 2.0f, 3.0f, 4.0f };
        StereoOutput recOut (4);
        engine.processBlock (input.data(), recOut.ptrs, 2, 4, 1.0f, /*playbackGain*/1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        // Ask for 6 samples from a 4-sample loop: expect [1,2,3,4,1,2], playbackPos ends at 2.
        StereoOutput out (6);
        engine.processBlock (nullptr, out.ptrs, 2, 6, 1.0f, /*playbackGain*/1.0f, 0.0f);
        const float expected[6] = { 1.0f, 2.0f, 3.0f, 4.0f, 1.0f, 2.0f };
        for (int i = 0; i < 6; ++i)
            assert (nearlyEqual (out.left[(size_t) i], expected[(size_t) i]));
        assert (state.playbackPos.load() == 2);
    }

    // ---- Overdub mixing, no wrap: loopBuf and output both get orig + input*gain. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        std::vector<float> base = { 1.0f, 1.0f, 1.0f, 1.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, /*playbackGain*/1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        engine.startOverdub();
        settleOverdubRamp (engine);
        assert (engine.getState() == LoopState::Overdubbing);

        std::vector<float> overdub = { 0.5f, -0.5f, 1.0f, 2.0f };
        StereoOutput out (4);
        engine.processBlock (overdub.data(), out.ptrs, 2, 4, /*inputGain*/0.5f, /*playbackGain*/1.0f, 0.0f);

        const float expected[4] = { 1.25f, 0.75f, 1.5f, 2.0f }; // base[i] + overdub[i]*0.5
        for (int i = 0; i < 4; ++i)
        {
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, i), expected[(size_t) i]));
            assert (nearlyEqual (out.left[(size_t) i], expected[(size_t) i]));
        }
    }

    // ---- Overdub mixing WITH wrap: index 0 accumulates two contributions
    // within the same processBlock call (regression test for the scalar ->
    // FloatVectorOperations::addWithMultiply conversion). ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        std::vector<float> base = { 10.0f, 20.0f, 30.0f, 40.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, /*playbackGain*/1.0f, 0.0f);
        engine.stopRecordingAndPlay();
        engine.startOverdub();
        settleOverdubRamp (engine);

        // 5 input samples over a 4-sample loop: chunk1 = indices 0..3, chunk2 wraps
        // to index 0 for the 5th sample -- index 0 gets input[0] AND input[4].
        std::vector<float> overdub = { 1.0f, 2.0f, 3.0f, 4.0f, 100.0f };
        StereoOutput out (5);
        engine.processBlock (overdub.data(), out.ptrs, 2, 5, /*inputGain*/1.0f, /*playbackGain*/1.0f, 0.0f);

        assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 0), 10.0f + 1.0f + 100.0f));
        assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 1), 20.0f + 2.0f));
        assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 2), 30.0f + 3.0f));
        assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 3), 40.0f + 4.0f));

        // Output: samples 0..3 read loopBuf right after chunk1 (single contribution);
        // sample 4 reads loopBuf right after chunk2 (double contribution at index 0).
        assert (nearlyEqual (out.left[0], 10.0f + 1.0f));
        assert (nearlyEqual (out.left[1], 20.0f + 2.0f));
        assert (nearlyEqual (out.left[2], 30.0f + 3.0f));
        assert (nearlyEqual (out.left[3], 40.0f + 4.0f));
        assert (nearlyEqual (out.left[4], 10.0f + 1.0f + 100.0f));
    }

    // ---- Monitor mix: identical across the LoopState cases where loopBuf's
    // content is silent (adds, doesn't overwrite). Overdubbing is checked
    // separately below: it also writes input*inputGain into loopBuf and
    // mixes that write back into the SAME output call, so its output
    // correctly includes an extra loop-mix term the others don't have. ----
    {
        std::vector<float> input = { 0.2f, -0.4f };

        auto runInState = [&] (void (*arrange) (LoopEngine&)) -> float
        {
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            arrange (engine);

            StereoOutput out (2);
            out.fill (0.1f); // non-zero, to prove monitor mix ADDS rather than overwrites
            engine.processBlock (input.data(), out.ptrs, 2, 2, /*inputGain*/1.0f, /*playbackGain*/1.0f, /*monitorGain*/2.0f);
            return out.left[0];
        };

        const float monitorOnlyExpected = 0.1f + input[0] * 2.0f; // fill + input*monitorGain

        assert (nearlyEqual (runInState ([] (LoopEngine&) {}), monitorOnlyExpected)); // Empty
        assert (nearlyEqual (runInState ([] (LoopEngine& e) { e.startRecording(); }), monitorOnlyExpected)); // Recording

        assert (nearlyEqual (runInState ([] (LoopEngine& e)
        {
            e.startRecording();
            std::vector<float> zero (4, 0.0f);
            StereoOutput dummy (4);
            e.processBlock (zero.data(), dummy.ptrs, 2, 4, 1.0f, /*playbackGain*/1.0f, 0.0f);
            e.stopRecordingAndPlay();
        }), monitorOnlyExpected)); // Playing -- loop content is silent (recorded zeros)

        // Overdubbing: same processBlock call writes input[0]*inputGain into
        // the (currently silent) loopBuf, then immediately mixes that fresh
        // write back into the output -- so it picks up an extra loop-mix
        // term on top of the monitor term.
        const float overdubExpected = 0.1f + input[0] * /*inputGain*/1.0f + input[0] * /*monitorGain*/2.0f;
        assert (nearlyEqual (runInState ([] (LoopEngine& e)
        {
            e.startRecording();
            std::vector<float> zero (4, 0.0f);
            StereoOutput dummy (4);
            e.processBlock (zero.data(), dummy.ptrs, 2, 4, 1.0f, /*playbackGain*/1.0f, 0.0f);
            e.stopRecordingAndPlay();
            e.startOverdub();
            settleOverdubRamp (e);
        }), overdubExpected)); // Overdubbing
    }

    // ---- Layer snapshot lifecycle: capture on stop-record, on stop-overdub,
    // pop on undo, restore on redo. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        std::vector<float> base = { 5.0f, 6.0f, 7.0f, 8.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, /*playbackGain*/1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        assert (engine.getLayerSnapshots().size() == 1);
        assert (nearlyEqual (engine.getLayerSnapshots()[0].getSample (0, 0), 5.0f));

        engine.startOverdub();
        settleOverdubRamp (engine);
        std::vector<float> overdub = { 1.0f, 1.0f, 1.0f, 1.0f };
        StereoOutput odOut (4);
        engine.processBlock (overdub.data(), odOut.ptrs, 2, 4, 1.0f, /*playbackGain*/1.0f, 0.0f);
        engine.stopOverdub();

        assert (engine.getLayerSnapshots().size() == 2);
        assert (nearlyEqual (engine.getLayerSnapshots()[1].getSample (0, 0), 6.0f)); // 5 + 1

        engine.undoOverdub();
        assert (engine.getLayerSnapshots().size() == 1);
        assert (state.undoAvailable.load() == false);
        assert (state.redoAvailable.load() == true);

        engine.redoOverdub();
        assert (engine.getLayerSnapshots().size() == 2);
        assert (nearlyEqual (engine.getLayerSnapshots()[1].getSample (0, 0), 6.0f));
    }

    // ---- cancelOverdub: discards the in-progress layer, restores the exact
    // pre-overdub loop (no remnant of live input), nothing to undo/redo. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        std::vector<float> base = { 5.0f, 6.0f, 7.0f, 8.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        engine.startOverdub();
        settleOverdubRamp (engine);
        std::vector<float> overdub = { 1.0f, 1.0f, 1.0f, 1.0f };
        StereoOutput odOut (4);
        engine.processBlock (overdub.data(), odOut.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);

        engine.cancelOverdub();
        assert (engine.getState() == LoopState::Playing);
        assert (state.undoAvailable.load() == false);
        assert (state.redoAvailable.load() == false);
        assert (engine.getLayerSnapshots().size() == 1);

        // Keep feeding live input: the punch-out ramp must NOT write into the restored loop.
        for (int b = 0; b < 4; ++b)
        {
            StereoOutput o (4);
            engine.processBlock (overdub.data(), o.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        }
        for (int i = 0; i < 4; ++i)
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, i), base[(size_t) i]));

        // No-op outside Overdubbing
        engine.cancelOverdub();
        assert (engine.getState() == LoopState::Playing);
    }

    // ---- undoOverdub straight out of an overdub: restored loop stays clean ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();
        std::vector<float> base = { 5.0f, 6.0f, 7.0f, 8.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();
        engine.startOverdub();
        settleOverdubRamp (engine);
        std::vector<float> overdub = { 1.0f, 1.0f, 1.0f, 1.0f };
        StereoOutput odOut (4);
        engine.processBlock (overdub.data(), odOut.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);

        engine.undoOverdub();
        assert (engine.getState() == LoopState::Playing);
        for (int b = 0; b < 4; ++b)
        {
            StereoOutput o (4);
            engine.processBlock (overdub.data(), o.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        }
        for (int i = 0; i < 4; ++i)
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, i), base[(size_t) i]));
    }

    // ---- stop() straight out of an overdub still ramps the layer out (no step baked into the loop) ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();
        std::vector<float> zeros (100, 0.0f), ones (100, 1.0f);
        for (int b = 0; b < 10; ++b)
        {
            StereoOutput o (100);
            engine.processBlock (zeros.data(), o.ptrs, 2, 100, 1.0f, 1.0f, 0.0f);
        }
        engine.stopRecordingAndPlay();                 // a silent 1000-sample loop
        engine.startOverdub();
        for (int b = 0; b < 5; ++b)                    // overdub a constant 1.0 past the punch-in ramp
        {
            StereoOutput o (100);
            engine.processBlock (ones.data(), o.ptrs, 2, 100, 1.0f, 1.0f, 0.0f);
        }
        engine.stop();                                 // Space / stop-all mid-overdub
        for (int b = 0; b < 2; ++b)
        {
            StereoOutput o (100);
            engine.processBlock (ones.data(), o.ptrs, 2, 100, 1.0f, 1.0f, 0.0f);
        }
        assert (engine.getState() == LoopState::Stopped);
        float maxStep = 0.0f;
        for (int i = 1; i < 1000; ++i)
            maxStep = std::max (maxStep, std::fabs (engine.getLoopBuffer().getSample (0, i) - engine.getLoopBuffer().getSample (0, i - 1)));
        assert (maxStep < 0.05f);                      // was a 1.0 step where the overdub was cut
    }

    // ---- Playback gain scales playback output only -- never what is recorded
    // or overdubbed into the loop. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        const int N = 1000;
        std::vector<float> base ((size_t) N, 0.5f);
        StereoOutput recOut (N);
        // playbackGain 0 while recording: must not affect the recorded content.
        engine.processBlock (base.data(), recOut.ptrs, 2, N, 1.0f, /*playbackGain*/0.0f, 0.0f);
        engine.stopRecordingAndPlay();
        for (int i : { 300, 500, 700 })
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, i), 0.5f));

        StereoOutput out (N);
        // AUD-L1: a gain change ramps across the block, so the first block after 0 -> 0.5 is half way at its midpoint;
        // settle one block, then the gain is exact.
        engine.processBlock (nullptr, out.ptrs, 2, N, 1.0f, /*playbackGain*/0.5f, 0.0f);
        assert (nearlyEqual (out.left[500], 0.125f, 1e-3f));
        out.fill (0.0f);   // engines add into the output
        engine.processBlock (nullptr, out.ptrs, 2, N, 1.0f, /*playbackGain*/0.5f, 0.0f);
        assert (nearlyEqual (out.left[500], 0.25f));
        assert (nearlyEqual (out.right[500], 0.25f));
        // Loop content itself is untouched by playback gain.
        assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 500), 0.5f));

        StereoOutput zeroOut (N);
        engine.processBlock (nullptr, zeroOut.ptrs, 2, N, 1.0f, /*playbackGain*/0.0f, 0.0f);   // ramps 0.5 -> 0 over this block
        zeroOut.fill (0.0f);
        engine.processBlock (nullptr, zeroOut.ptrs, 2, N, 1.0f, /*playbackGain*/0.0f, 0.0f);
        assert (nearlyEqual (zeroOut.left[500], 0.0f));

        // Overdub: input is written at inputGain (not playbackGain); output is scaled.
        engine.startOverdub();
        settleOverdubRamp (engine); // 240 samples; position advances, wrap-safe below
        std::vector<float> od ((size_t) N, 0.0f);
        StereoOutput odOut (N);
        engine.processBlock (od.data(), odOut.ptrs, 2, N, 1.0f, /*playbackGain*/0.5f, 0.0f);   // 0 -> 0.5 ramp
        odOut.fill (0.0f);
        engine.processBlock (od.data(), odOut.ptrs, 2, N, 1.0f, /*playbackGain*/0.5f, 0.0f);
        assert (nearlyEqual (odOut.left[500], 0.25f));
    }

    // ---- Seam fades: closing a recording fades the loop head/tail so the
    // wrap point has no discontinuity. A ramp that jumps 1.0 at the seam is
    // the worst case without fades. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        const int N = 2000;
        std::vector<float> ramp ((size_t) N);
        for (int i = 0; i < N; ++i)
            ramp[(size_t) i] = -0.5f + static_cast<float> (i) / static_cast<float> (N - 1);

        StereoOutput recOut (N);
        engine.processBlock (ramp.data(), recOut.ptrs, 2, N, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        // Fades are applied on the first playback block.
        const int total = 3 * N;
        std::vector<float> played;
        for (int block = 0; block < total / 100; ++block)
        {
            StereoOutput out (100);
            engine.processBlock (nullptr, out.ptrs, 2, 100, 1.0f, 1.0f, 0.0f);
            played.insert (played.end(), out.left.begin(), out.left.end());
        }

        const auto& buf = engine.getLoopBuffer();
        assert (nearlyEqual (buf.getSample (0, 0), 0.0f));
        assert (nearlyEqual (buf.getSample (0, N - 1), 0.0f));
        // Middle (outside the 5 ms = 240 sample fade zones) is untouched.
        assert (nearlyEqual (buf.getSample (0, 1000), ramp[1000]));

        float maxJump = 0.0f;
        for (size_t i = 1; i < played.size(); ++i)
            maxJump = std::max (maxJump, std::fabs (played[i] - played[i - 1]));
        assert (maxJump < 0.02f); // would be ~1.0 at each wrap without fades
    }

    // ---- Undo seam continuity: overdubbing immediately after closing a recording (before the
    // audio thread ran its post-record block) must still snapshot the FADED loop, so undo
    // restores a click-free seam. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        const int N = 2000;
        std::vector<float> ramp ((size_t) N);
        for (int i = 0; i < N; ++i)
            ramp[(size_t) i] = -0.5f + static_cast<float> (i) / static_cast<float> (N - 1);
        StereoOutput recOut (N);
        engine.processBlock (ramp.data(), recOut.ptrs, 2, N, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();
        engine.startOverdub();   // no audio block in between

        std::vector<float> od ((size_t) 100, 0.0f);
        for (int b = 0; b < 40; ++b)
        {
            StereoOutput out (100);
            engine.processBlock (od.data(), out.ptrs, 2, 100, 1.0f, 1.0f, 0.0f);
        }
        engine.stopOverdub();
        engine.undoOverdub();

        const auto& buf = engine.getLoopBuffer();
        assert (nearlyEqual (buf.getSample (0, 0), 0.0f));
        assert (nearlyEqual (buf.getSample (0, N - 1), 0.0f));
        assert (nearlyEqual (buf.getSample (0, 1000), ramp[1000]));
        // Wrap-around step is small (no ~1.0 jump).
        assert (std::fabs (buf.getSample (0, 0) - buf.getSample (0, N - 1)) < 0.02f);
    }

    // ---- Seam fades also apply when the recording auto-closes at the max length. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (1000.0);   // tiny rate => tiny max length
        engine.startRecording();

        std::vector<float> ones (1000, 1.0f);
        StereoOutput out (1000);
        for (int i = 0; i < 400 && state.loopState.load() == static_cast<int> (LoopState::Recording); ++i)
            engine.processBlock (ones.data(), out.ptrs, 2, 1000, 1.0f, 1.0f, 0.0f);
        assert (state.loopState.load() == static_cast<int> (LoopState::Playing));

        StereoOutput out2 (64);
        engine.processBlock (nullptr, out2.ptrs, 2, 64, 1.0f, 1.0f, 0.0f);   // first post-record block
        const auto& buf = engine.getLoopBuffer();
        assert (nearlyEqual (buf.getSample (0, 0), 0.0f));
        assert (buf.getSample (0, 1) < 0.9f);   // head is ramping, not a hard 1.0
    }

    // ---- Overdub punch ramps: input ramps in over ~5 ms on punch-in and out
    // on punch-out instead of stepping. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        const int N = 1000;
        std::vector<float> silence ((size_t) N, 0.0f);
        StereoOutput recOut (N);
        engine.processBlock (silence.data(), recOut.ptrs, 2, N, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        // One Playing block so the recording-close bookkeeping is done, pos back at 0.
        StereoOutput playOut (N);
        engine.processBlock (nullptr, playOut.ptrs, 2, N, 1.0f, 1.0f, 0.0f);

        engine.startOverdub();
        std::vector<float> ones ((size_t) N, 1.0f);
        StereoOutput odOut (N);
        engine.processBlock (ones.data(), odOut.ptrs, 2, N, 1.0f, 1.0f, 0.0f);

        const auto& buf = engine.getLoopBuffer();
        assert (buf.getSample (0, 0) > 0.0f && buf.getSample (0, 0) < 0.01f);   // starts near 0, no step
        assert (nearlyEqual (buf.getSample (0, 119), 0.5f, 1e-4f));            // linear ramp
        assert (nearlyEqual (buf.getSample (0, 239), 1.0f, 1e-4f));            // full level after 5 ms
        assert (nearlyEqual (buf.getSample (0, 500), 1.0f, 1e-4f));

        // Punch-out: stop overdub, keep feeding input. The envelope ramps 1 -> 0
        // over the same samples the punch-in ramped up, so the sum is exactly 1.0
        // for the ramp region and nothing more is added afterwards.
        engine.stopOverdub();
        assert (engine.getState() == LoopState::Playing);
        StereoOutput outOut (N);
        engine.processBlock (ones.data(), outOut.ptrs, 2, N, 1.0f, 1.0f, 0.0f);
        assert (nearlyEqual (buf.getSample (0, 0), 1.0f, 1e-4f));
        assert (nearlyEqual (buf.getSample (0, 100), 1.0f, 1e-4f));
        assert (nearlyEqual (buf.getSample (0, 500), 1.0f, 1e-4f)); // no further input after the ramp
    }

    // ---- Quantized length: late stops snap down, real overshoots round up. ----
    {
        const int64_t m = 1000;
        assert (LoopEngine::quantizedMultiplier (1, m, 8) == 1);       // very short -> 1x
        assert (LoopEngine::quantizedMultiplier (999, m, 8) == 1);     // just early -> 1x
        assert (LoopEngine::quantizedMultiplier (2000, m, 8) == 2);    // exact
        assert (LoopEngine::quantizedMultiplier (2050, m, 8) == 2);    // 5% late -> snaps down (was 3x)
        assert (LoopEngine::quantizedMultiplier (2249, m, 8) == 2);    // just under 25% late
        assert (LoopEngine::quantizedMultiplier (2250, m, 8) == 3);    // 25% late -> rounds up
        assert (LoopEngine::quantizedMultiplier (1100, m, 8) == 1);    // 10% past 1x -> 1x
        assert (LoopEngine::quantizedMultiplier (20000, m, 8) == 8);   // clamped to max
        assert (LoopEngine::quantizedMultiplier (500, 0, 8) == 1);     // no master -> 1x
    }

    // ---- stopRecordingQuantized: late stop trims to the lower multiple. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();

        std::vector<float> input (210, 0.5f);   // 2.1x a 100-sample master
        StereoOutput out (210);
        engine.processBlock (input.data(), out.ptrs, 2, 210, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingQuantized (100, 8);

        assert (engine.getState() == LoopState::Playing);
        assert (engine.getLoopLengthSamples() == 200);
    }

    // ---- Later loops are any whole number of master loops (no 8x cap); silence at the end is kept. ----
    {
        const int64_t m = 1000;
        for (int n = 1; n <= 64; ++n)
        {
            assert (LoopEngine::quantizedMultiplier (n * m, m, 100000) == n);              // exact
            assert (LoopEngine::quantizedMultiplier (n * m - 300, m, 100000) == n);        // 30 % early -> rounds up
            assert (LoopEngine::quantizedMultiplier (n * m + 200, m, 100000) == n);        // 20 % late -> snaps down
            assert (LoopEngine::quantizedMultiplier (n * m + 250, m, 100000) == n + 1);    // 25 % late -> up
        }
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        for (int n : { 17, 64 })
        {
            engine.startRecording();
            std::vector<float> tone (100, 0.5f), silence (100, 0.0f);
            StereoOutput out (100);
            for (int i = 0; i < n * 10 - 10; ++i)       // (n-1) bars of tone, then 1 bar of silence; 10 x 100 = 1000 per bar
                engine.processBlock (tone.data(), out.ptrs, 2, 100, 1.0f, 1.0f, 0.0f);
            for (int i = 0; i < 10; ++i)
                engine.processBlock (silence.data(), out.ptrs, 2, 100, 1.0f, 1.0f, 0.0f);
            engine.stopRecordingQuantized (m);
            assert (engine.getLoopLengthSamples() == n * m);
            assert (state.loopLength.load() == n * m);
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, (int) ((n - 1) * m - 1)), 0.5f));
            for (int i = (int) ((n - 1) * m); i < n * m; ++i)
                assert (engine.getLoopBuffer().getSample (0, i) == 0.0f);                  // silent last bar kept
            engine.stop();
            engine.clear();
        }
    }

    // ---- Max loop length still limits a later loop, as a whole number of master loops. ----
    {
        const int64_t m = 5000000;                       // 14.4M-sample buffer holds 2 of these
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();
        std::vector<float> in (512, 0.25f);
        StereoOutput out (512);
        for (int64_t done = 0; done < 12600000; done += 512)   // 2.52 x master
            engine.processBlock (in.data(), out.ptrs, 2, 512, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingQuantized (m);
        assert (engine.getLoopLengthSamples() == 2 * m);       // 3x would not fit
        assert (engine.getLoopLengthSamples() <= engine.getLoopBuffer().getNumSamples());
    }

    // ================= RC sync (queued record start on master boundaries) =================
    {
        // Distinct per-sample input: value depends on the absolute sample index.
        auto sampleAt = [] (int64_t abs) { return 0.001f * static_cast<float> (abs % 1000 + 1); };
        auto makeBlock = [&] (int64_t startAbs, int n)
        {
            std::vector<float> v (static_cast<size_t> (n));
            for (int i = 0; i < n; ++i)
                v[(size_t) i] = sampleAt (startAbs + i);
            return v;
        };
        auto runBlock = [&] (LoopEngine& e, int64_t clock, int n, int64_t masterLen, int64_t comp = 0)
        {
            MasterTimeline tl;
            tl.masterLength = masterLen;
            tl.clock = clock;
            tl.running = true;
            tl.compensationSamples = comp;
            auto in = makeBlock (clock, n);
            StereoOutput out (n);
            e.processBlock (in.data(), out.ptrs, 2, n, 1.0f, 1.0f, 0.0f, tl);
        };

        // ---- armed -> recording at the exact boundary sample, mid-block ----
        {
            // Use a long master so the grace window (3840 @ 48k) does not swallow the test.
            const int64_t M = 20000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            runBlock (engine, 5050, 100, M);
            engine.armRecordingAtBoundary();
            assert (engine.getState() == LoopState::Armed);

            // Blocks of 100 until the boundary (clock 20000) is inside the block starting at 19950.
            for (int64_t clock = 5150; clock < 19950; clock += 100)
            {
                runBlock (engine, clock, 100, M);
                assert (engine.getState() == LoopState::Armed);
            }
            runBlock (engine, 19950, 100, M);              // boundary at offset 50 of this block
            assert (engine.getState() == LoopState::Recording);
            assert (state.recordPos.load() == 50);
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 0), sampleAt (20000)));
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 49), sampleAt (20049)));

            // Keep recording to 2.1 masters (42000) then stop: late 10% -> snaps down to 2x.
            int64_t clock = 20050;
            while (clock < 20000 + 2 * M + 2000)
            {
                runBlock (engine, clock, 50, M);
                clock += 50;
            }
            const int64_t recorded = state.recordPos.load();
            assert (recorded == clock - 20000);
            engine.stopRecordingQuantized (M, 8);
            assert (engine.getState() == LoopState::Playing);
            assert (engine.getLoopLengthSamples() == 2 * M);

            // Playback stays on the master timeline: next block starts at recorded % length (2000).
            MasterTimeline tl; tl.masterLength = M; tl.clock = clock; tl.running = true;
            StereoOutput out (4);
            engine.processBlock (nullptr, out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f, tl);
            const auto expectedPos = recorded % (2 * M);
            for (int i = 0; i < 4; ++i)   // a loop closed off the bar joins mid-waveform: 5 ms declick fade-in (240 samples @ 48 kHz)
                assert (nearlyEqual (out.left[(size_t) i], engine.getLoopBuffer().getSample (0, (int) expectedPos + i) * (float) (i + 1) / 240.0f));
            assert (state.playbackPos.load() == expectedPos + 4);
            // Origin is the nominal boundary 20000, so index i plays at clock 20000 + i (mod 40000).
            assert (expectedPos == (clock - 20000) % (2 * M));

            // Resume must agree with the same phase (not clock % length, which is half a loop off here).
            engine.stop();
            engine.resume();
            MasterTimeline tl2; tl2.masterLength = M; tl2.clock = 70000; tl2.running = true;
            engine.processBlock (nullptr, out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f, tl2);
            assert (state.playbackPos.load() == (70000 - 20000) % (2 * M) + 4);
        }

        // ---- 2x loop starting on an ODD master cycle: boundary B=M, length 2M ----
        {
            const int64_t M = 1000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            runBlock (engine, 500, 100, M);                     // history so grace could apply
            engine.armRecordingAtBoundary();
            for (int64_t clock = 600; clock < 1000; clock += 100)
                runBlock (engine, clock, 100, M);
            for (int64_t clock = 1000; clock < 3000; clock += 100)   // record cycles 1 and 2
                runBlock (engine, clock, 100, M);
            assert (state.recordPos.load() >= 2000 - 100);
            engine.stopRecordingQuantized (M, 8);
            MasterTimeline tl; tl.masterLength = M; tl.clock = 3000; tl.running = true;
            StereoOutput out (4);
            engine.processBlock (nullptr, out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f, tl);
            // loop index 0 plays at clock 1000 (mod 2000): at clock 3000 it is back at index 0.
            assert (engine.getLoopLengthSamples() == 2000);
            assert (state.playbackPos.load() == 4);
            for (int i = 0; i < 4; ++i)
                assert (nearlyEqual (out.left[(size_t) i], engine.getLoopBuffer().getSample (0, i)));
        }

        // ---- stale arm: timeline stops while waiting -> starts at once, origin = its own clock ----
        {
            const int64_t M = 20000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            runBlock (engine, 5000, 100, M);
            engine.armRecordingAtBoundary();
            runBlock (engine, 5100, 100, M);
            assert (engine.getState() == LoopState::Armed);
            MasterTimeline tl; tl.masterLength = M; tl.clock = 0; tl.running = false;
            auto in = makeBlock (0, 64);
            StereoOutput out (64);
            engine.processBlock (in.data(), out.ptrs, 2, 64, 1.0f, 1.0f, 0.0f, tl);
            assert (engine.getState() == LoopState::Recording);
            assert (state.recordPos.load() == 64);
        }

        // ---- stop() drops a queued start ----
        {
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            engine.armRecordingAtBoundary();
            engine.stop();
            assert (engine.getState() == LoopState::Empty);
        }

        // ---- synced recording that hits the max length keeps its timeline phase ----
        {
            const int64_t M = 20000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            runBlock (engine, 5000, 100, M);
            engine.armRecordingAtBoundary();
            int64_t clock = 5100;
            while (engine.getState() != LoopState::Playing)
            {
                runBlock (engine, clock, 1000, M);
                clock += 1000;
            }
            const int64_t len = engine.getLoopLengthSamples();
            MasterTimeline tl; tl.masterLength = M; tl.clock = clock; tl.running = true;
            StereoOutput out (4);
            engine.processBlock (nullptr, out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f, tl);
            assert (state.playbackPos.load() == (clock - 20000) % len + 4);
        }

        // ---- late press within grace backfills from the input history ----
        {
            const int64_t M = 20000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            for (int64_t clock = 19800; clock < 20020; clock += 20)
                runBlock (engine, clock, 20, M);           // history through clock 20019 (boundary at 20000)
            engine.armRecordingAtBoundary();
            runBlock (engine, 20020, 20, M);               // pressed 20 samples after the boundary
            assert (engine.getState() == LoopState::Recording);
            assert (state.recordPos.load() == 40);         // 20 backfilled + 20 live
            for (int i = 0; i < 40; ++i)
                assert (nearlyEqual (engine.getLoopBuffer().getSample (0, i), sampleAt (20000 + i)));
        }

        // ---- late press beyond grace waits for the next boundary ----
        {
            const int64_t M = 20000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            runBlock (engine, 20000 + 5000, 100, M);
            engine.armRecordingAtBoundary();
            runBlock (engine, 25100, 100, M);              // 5100 samples late > 80 ms grace
            assert (engine.getState() == LoopState::Armed);
        }

        // ---- grace needs enough history, otherwise it waits ----
        {
            const int64_t M = 20000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            engine.armRecordingAtBoundary();               // no history at all
            runBlock (engine, 20100, 100, M);              // 100 samples after the boundary
            assert (engine.getState() == LoopState::Armed);
        }

        // ---- latency compensation delays the start by comp samples ----
        {
            const int64_t M = 20000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            runBlock (engine, 18950, 100, M, 30);
            engine.armRecordingAtBoundary();
            for (int64_t clock = 19050; clock < 19950; clock += 100)
                runBlock (engine, clock, 100, M, 30);
            runBlock (engine, 19950, 100, M, 30);          // boundary at offset 50, + 30 comp = offset 80
            assert (engine.getState() == LoopState::Recording);
            assert (state.recordPos.load() == 20);
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 0), sampleAt (20030)));
        }

        // ---- timeline not running (nothing playing): start immediately ----
        {
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            engine.armRecordingAtBoundary();
            MasterTimeline tl; tl.masterLength = 20000; tl.clock = 0; tl.running = false;
            auto in = makeBlock (0, 64);
            StereoOutput out (64);
            engine.processBlock (in.data(), out.ptrs, 2, 64, 1.0f, 1.0f, 0.0f, tl);
            assert (engine.getState() == LoopState::Recording);
            assert (state.recordPos.load() == 64);
        }

        // ---- cancel arm ----
        {
            const int64_t M = 20000;
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            runBlock (engine, 5000, 100, M);
            engine.armRecordingAtBoundary();
            assert (engine.cancelArm());
            assert (engine.getState() == LoopState::Empty);
            runBlock (engine, 19950, 100, M);              // the boundary passes: nothing records
            assert (engine.getState() == LoopState::Empty);
            assert (! engine.cancelArm());                 // nothing to cancel

            // Re-arming works and records at the next boundary.
            engine.armRecordingAtBoundary();
            runBlock (engine, 39950, 100, M);
            assert (engine.getState() == LoopState::Recording);
            assert (! engine.cancelArm());                 // too late: audio thread already started
            assert (engine.getState() == LoopState::Recording);
        }

        // ---- first loop (no master) is unchanged: free start, plays from 0 ----
        {
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            engine.startRecording();
            assert (engine.getState() == LoopState::Recording);
            auto in = makeBlock (0, 4);   // 4 samples: too short for seam fades, values round-trip exactly
            StereoOutput out (4);
            engine.processBlock (in.data(), out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);   // default timeline
            engine.stopRecordingAndPlay();
            StereoOutput play (4);
            engine.processBlock (nullptr, play.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
            for (int i = 0; i < 4; ++i)
                assert (nearlyEqual (play.left[(size_t) i], in[(size_t) i]));
        }

        // ---- resume rejoins the master timeline; without one it restarts at 0 ----
        {
            TrackState state;
            LoopEngine engine (state);
            engine.prepare (48000.0);
            engine.startRecording();
            auto in = makeBlock (0, 200);
            StereoOutput out (200);
            engine.processBlock (in.data(), out.ptrs, 2, 200, 1.0f, 1.0f, 0.0f);
            engine.stopRecordingAndPlay();
            StereoOutput play (10);
            engine.processBlock (nullptr, play.ptrs, 2, 10, 1.0f, 1.0f, 0.0f);
            engine.stop();
            engine.resume();
            MasterTimeline tl; tl.masterLength = 200; tl.clock = 450; tl.running = true;
            engine.processBlock (nullptr, play.ptrs, 2, 10, 1.0f, 1.0f, 0.0f, tl);
            assert (state.playbackPos.load() == 60);       // 450 % 200 = 50, + 10 samples

            engine.stop();
            engine.resume();
            engine.processBlock (nullptr, play.ptrs, 2, 10, 1.0f, 1.0f, 0.0f);   // no timeline
            assert (state.playbackPos.load() == 10);
        }
    }

    // ---- undo/redo guards: no history / wrong state = no-op, never starts playback ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);

        engine.undoOverdub();                       // Empty
        engine.redoOverdub();
        assert (engine.getState() == LoopState::Empty);

        engine.startRecording();
        std::vector<float> base = { 5.0f, 6.0f, 7.0f, 8.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        engine.undoOverdub();                       // Recording
        engine.redoOverdub();
        assert (engine.getState() == LoopState::Recording);
        engine.stopRecordingAndPlay();

        engine.redoOverdub();                       // Playing, no redo history: loop untouched
        engine.undoOverdub();                       // Playing, no undo history
        assert (engine.getState() == LoopState::Playing);
        for (int i = 0; i < 4; ++i)
            assert (nearlyEqual (engine.getLoopBuffer().getSample (0, i), base[(size_t) i]));

        engine.startOverdub();
        settleOverdubRamp (engine);
        std::vector<float> od = { 1.0f, 1.0f, 1.0f, 1.0f };
        StereoOutput odOut (4);
        engine.processBlock (od.data(), odOut.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        engine.stopOverdub();
        engine.stop();
        assert (engine.getState() == LoopState::Stopped);
        engine.undoOverdub();                       // Stopped: restores but stays Stopped
        assert (engine.getState() == LoopState::Stopped);
        assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 0), 5.0f));
        engine.redoOverdub();
        assert (engine.getState() == LoopState::Stopped);
        assert (nearlyEqual (engine.getLoopBuffer().getSample (0, 0), 6.0f));
    }

    // ---- clear() resets alignOnResume ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        state.alignOnResume.store (true);
        engine.clear();
        assert (! state.alignOnResume.load());
    }


    // ---- AUD-M1: stop()/resume()/overdub transitions only leave their documented source state ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.stop();                              // Empty: no-op (used to become a zero-length Stopped track)
        assert (engine.getState() == LoopState::Empty);
        engine.resume();                            // Empty: no-op (used to become a Playing track of length 0)
        assert (engine.getState() == LoopState::Empty);
        engine.startOverdub();
        engine.stopOverdub();
        assert (engine.getState() == LoopState::Empty);
        assert (! state.undoAvailable.load() && state.layerCount.load() == 0);

        // stop during the arm -> record transition: the audio thread already flipped Armed -> Recording, the
        // message thread's stop() lost the race. It must NOT turn the Recording track into a zero-length Stopped one.
        engine.armRecordingAtBoundary();
        assert (engine.getState() == LoopState::Armed);
        std::vector<float> in = { 0.1f, 0.2f, 0.3f, 0.4f };
        StereoOutput out (4);
        engine.processBlock (in.data(), out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);   // no timeline: starts at once
        assert (engine.getState() == LoopState::Recording);
        engine.stop();
        assert (engine.getState() == LoopState::Recording);
        engine.resume();
        engine.startOverdub();
        engine.stopOverdub();
        assert (engine.getState() == LoopState::Recording);
        engine.processBlock (in.data(), out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();
        assert (engine.getState() == LoopState::Playing && engine.getLoopLengthSamples() == 8);

        // stopOverdub on a Playing track adds no layer; stop on Armed still cancels.
        const int layers = state.layerCount.load();
        engine.stopOverdub();
        assert (engine.getState() == LoopState::Playing && state.layerCount.load() == layers);
        engine.resume();                            // Playing: no-op, no stale resume flag
        assert (! state.alignOnResume.load());
        engine.stop();
        assert (engine.getState() == LoopState::Stopped);
        engine.stop();                              // already Stopped
        engine.startOverdub();                      // Stopped: not allowed
        assert (engine.getState() == LoopState::Stopped && ! state.undoAvailable.load());
        engine.resume();
        assert (engine.getState() == LoopState::Playing);

        engine.clear();
        engine.armRecordingAtBoundary();
        engine.stop();
        assert (engine.getState() == LoopState::Empty);
    }

    // ---- AUD-L3: a take can never become a Playing track of length 0 ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();                    // closed before a single sample was recorded
        engine.stopRecordingAndPlay();
        assert (engine.getState() == LoopState::Empty && engine.getLoopLengthSamples() == 0);

        engine.startRecording();
        engine.stopRecordingQuantized (0);          // no master length: falls back to the plain close
        assert (engine.getState() == LoopState::Empty && engine.getLoopLengthSamples() == 0);

        engine.startRecording();
        engine.stopRecordingToGrid (0, 8);          // no grid unit
        assert (engine.getState() == LoopState::Empty && engine.getLoopLengthSamples() == 0);

        std::vector<float> in = { 0.1f, 0.2f, 0.3f, 0.4f };
        StereoOutput out (4);
        engine.startRecording();
        engine.processBlock (in.data(), out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingQuantized (0);          // with content: plain close at the recorded length
        assert (engine.getState() == LoopState::Playing && engine.getLoopLengthSamples() == 4);

        engine.clear();
        engine.startRecording();
        engine.processBlock (in.data(), out.ptrs, 2, 4, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingToGrid (0, 8);
        assert (engine.getState() == LoopState::Playing && engine.getLoopLengthSamples() == 4);
    }

    // ---- AUD-L2: startRecordingWithLength is clamped to the buffer (recordInto trusts the target) ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (1000.0);                // capacity 300000 samples
        const int64_t cap = engine.getBufferCapacity();
        engine.startRecordingWithLength (cap * 4);
        std::vector<float> in (static_cast<size_t> (cap + 5000), 0.5f);
        StereoOutput out (static_cast<int> (in.size()));
        engine.processBlock (in.data(), out.ptrs, 2, static_cast<int> (in.size()), 1.0f, 1.0f, 0.0f);
        assert (engine.getState() == LoopState::Playing);              // auto-closed at the buffer end, nothing written past it
        assert (engine.getLoopLengthSamples() == cap);
        engine.clear();
        engine.startRecordingWithLength (0);                           // nonsense length: refused
        assert (engine.getState() == LoopState::Empty);
    }

    // ---- AUD-L7: NaN / Inf flush ----
    {
        std::vector<float> v = { 0.25f, std::numeric_limits<float>::quiet_NaN(), -0.5f, std::numeric_limits<float>::infinity(),
                                 -std::numeric_limits<float>::infinity(), 0.0f };
        flushNonFinite (v.data(), static_cast<int> (v.size()));
        assert (v[0] == 0.25f && v[1] == 0.0f && v[2] == -0.5f && v[3] == 0.0f && v[4] == 0.0f && v[5] == 0.0f);
    }

    // ---- AUD-L4: declick ghost -- a capture can never rewrite the buffer once the audio thread activated it ----
    {
        DeclickGhost g;
        g.prepare (240, 16384);
        std::vector<float> loop (1000, 0.5f);
        assert (g.capture (loop.data(), 1000, 0, false));
        g.publish();
        float* none[2] = { nullptr, nullptr };
        g.activate (0);
        assert (g.active());
        assert (! g.capture (loop.data(), 1000, 0, false));            // fading: capture refused (busy before activated)
        g.apply (none, 2, 0, 100000, nullptr, 1.0f, nullptr, 1.0f);
        assert (! g.active());
        assert (g.capture (loop.data(), 1000, 0, false));              // finished: free again
    }


    // ---- AUD-M5 / APP-H1: a restart at the SAME sample rate keeps the loop bit-identical; a rate change clears ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();
        std::vector<float> input (2000);
        for (size_t i = 0; i < input.size(); ++i) input[i] = 0.3f * (float) std::sin (0.07 * (double) i);
        StereoOutput out (2000);
        engine.processBlock (input.data(), out.ptrs, 2, 2000, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();
        StereoOutput play (64);
        engine.processBlock (nullptr, play.ptrs, 2, 64, 1.0f, 1.0f, 0.0f);        // seam fades applied
        const std::vector<float> before (engine.getLoopBuffer().getReadPointer (0),
                                         engine.getLoopBuffer().getReadPointer (0) + 2000);

        // buffer-size change (same rate): content kept, track parked Stopped at 0, ready to resume
        assert (engine.prepare (48000.0,  true));
        assert (engine.getState() == LoopState::Stopped && engine.getLoopLengthSamples() == 2000);
        assert (std::memcmp (before.data(), engine.getLoopBuffer().getReadPointer (0), 2000 * sizeof (float)) == 0);
        engine.resume();
        StereoOutput after (16);
        engine.processBlock (nullptr, after.ptrs, 2, 16, 1.0f, 1.0f, 0.0f);
        assert (engine.getState() == LoopState::Playing);

        // old behaviour / non-keep path: full reset
        {
            TrackState s2; LoopEngine e2 (s2);
            e2.prepare (48000.0);
            e2.startRecording(); e2.processBlock (input.data(), out.ptrs, 2, 2000, 1.0f, 1.0f, 0.0f); e2.stopRecordingAndPlay();
            assert (! e2.prepare (48000.0,  false));
            assert (e2.getState() == LoopState::Empty && e2.getLoopLengthSamples() == 0);
        }

        // sample-rate change: cleared (capacity differs), even when keep was requested
        assert (! engine.prepare (44100.0,  true));
        assert (engine.getState() == LoopState::Empty && engine.getLoopLengthSamples() == 0);
        assert (engine.getLoopBuffer().getSample (0, 8) == 0.0f);
    }

    // ---- APP-M8: undo-clear brings the track back (audio bit-identical, undo layer included) ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();
        std::vector<float> input (1000);
        for (size_t i = 0; i < input.size(); ++i) input[i] = 0.4f * (float) std::sin (0.05 * (double) i);
        StereoOutput out (1000);
        engine.processBlock (input.data(), out.ptrs, 2, 1000, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();
        StereoOutput play (32);
        engine.processBlock (nullptr, play.ptrs, 2, 32, 1.0f, 1.0f, 0.0f);
        engine.startOverdub();                                       // gives the track an undo layer
        std::vector<float> in2 (1000, 0.1f);
        engine.processBlock (in2.data(), out.ptrs, 2, 1000, 1.0f, 1.0f, 0.0f);
        engine.stopOverdub();
        LoopEngine::SaveSnapshot ref;
        assert (engine.captureForSave (ref) && ! ref.undo.empty());

        ClearUndo undo;
        const double t0 = 1000.0;
        assert (undo.clearAndKeep (engine, 2, 1000, 0, t0, 7));
        assert (engine.getState() == LoopState::Empty && engine.getLoopLengthSamples() == 0);
        assert (undo.isValid() && undo.track() == 2 && undo.masterLength() == 1000);
        assert (undo.restore (engine, t0 + 5000.0, 7, false));
        assert (engine.getState() == LoopState::Stopped && engine.getLoopLengthSamples() == 1000);
        LoopEngine::SaveSnapshot back;
        assert (engine.captureForSave (back));
        assert (back.loop == ref.loop && back.undo == ref.undo);     // loop AND undo layer
        assert (! undo.isValid());                                   // one level only

        // the window closes: another track recording / overdubbing / arming
        assert (undo.clearAndKeep (engine, 1, 1000, 0, t0, 7));
        assert (! undo.refresh (t0 + 100.0, 7, true));
        // ... after 30 s (injected clock): the Undo pedal must not resurrect an old clear
        assert (engine.getState() == LoopState::Empty);
        {
            TrackState s3; LoopEngine e3 (s3); e3.prepare (48000.0);
            e3.startRecording(); e3.processBlock (input.data(), out.ptrs, 2, 1000, 1.0f, 1.0f, 0.0f); e3.stopRecordingAndPlay();
            assert (undo.clearAndKeep (e3, 0, 1000, 0, t0, 7));
            assert (! undo.restore (e3, t0 + ClearUndo::EXPIRY_MS + 1.0, 7, false) && e3.getState() == LoopState::Empty);
            assert (undo.clearAndKeep (e3, 0, 1000, 0, t0, 7) == false);   // nothing left to keep on an Empty track
            // context change (group / song / tempo): closed
            e3.installLoop (back.loop.data(), 1000, nullptr, 0);
            assert (undo.clearAndKeep (e3, 0, 1000, 0, t0, 7));
            assert (! undo.restore (e3, t0 + 10.0, 8, false) && e3.getState() == LoopState::Empty);
            // inside the window, same context: back
            e3.installLoop (back.loop.data(), 1000, nullptr, 0);
            assert (undo.clearAndKeep (e3, 0, 1000, 0, t0, 7));
            assert (undo.restore (e3, t0 + ClearUndo::EXPIRY_MS - 1.0, 7, false) && e3.getState() == LoopState::Stopped);
        }
    }

    // ---- AUD-M5: restart (keep mode) while Overdubbing / Recording / Armed ----
    {
        std::vector<float> input (1000);
        for (size_t i = 0; i < input.size(); ++i) input[i] = 0.4f * (float) std::sin (0.05 * (double) i);
        StereoOutput out (1000);
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0);
        engine.startRecording();
        engine.processBlock (input.data(), out.ptrs, 2, 1000, 1.0f, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();
        StereoOutput play (32);
        engine.processBlock (nullptr, play.ptrs, 2, 32, 1.0f, 1.0f, 0.0f);
        LoopEngine::SaveSnapshot pre;
        assert (engine.captureForSave (pre));

        engine.startOverdub();
        std::vector<float> loud (500, 0.5f);
        StereoOutput o2 (500);
        engine.processBlock (loud.data(), o2.ptrs, 2, 500, 1.0f, 1.0f, 0.0f);     // half a layer written
        assert (engine.getState() == LoopState::Overdubbing);
        assert (engine.prepare (48000.0,  true));
        assert (engine.getState() == LoopState::Stopped);
        LoopEngine::SaveSnapshot post;
        assert (engine.captureForSave (post));
        assert (post.loop == pre.loop && post.undo.empty());                       // pre-overdub content, no half layer, no undo
        assert (! state.undoAvailable.load() && ! state.redoAvailable.load());

        // Recording / Armed at restart: nothing finished to keep -> Empty
        TrackState s2; LoopEngine e2 (s2);
        e2.prepare (48000.0);
        e2.startRecording();
        e2.processBlock (input.data(), out.ptrs, 2, 400, 1.0f, 1.0f, 0.0f);
        assert (! e2.prepare (48000.0,  true));
        assert (e2.getState() == LoopState::Empty && e2.getLoopLengthSamples() == 0);
        TrackState s3; LoopEngine e3 (s3);
        e3.prepare (48000.0);
        e3.armRecordingAtBoundary (1000);
        assert (e3.getState() == LoopState::Armed);
        assert (! e3.prepare (48000.0,  true));
        assert (e3.getState() == LoopState::Empty);
    }

    // ---- APP-L1: the first overdub on a loaded loop must not feed the whole loop in one frame ----
    {
        int64_t last = 0;                                            // 0 = what clearAll / session load leaves behind
        auto r = thumbfeed::next (true, 240000, last);               // Overdubbing: recordPos == loop length
        assert (r.count == 0 && last == 240000);
        last = 0;
        r = thumbfeed::next (false, 480, last);                      // Recording still feeds incrementally
        assert (r.from == 0 && r.count == 480 && last == 480);
        r = thumbfeed::next (false, 960, last);
        assert (r.from == 480 && r.count == 480);
        r = thumbfeed::next (false, 960, last);
        assert (r.count == 0);
    }


    //==========================================================================
    // B5 (timing accuracy)
    //==========================================================================
    {
        // Helper: a playing loop of `len` samples of `value`, playhead advanced past the head/declick fades.
        auto makeLoop = [] (TrackState& st, LoopEngine& e, int len, float value)
        {
            (void) st;
            e.prepare (48000.0, 512);
            e.startRecording();
            std::vector<float> base ((size_t) len, value);
            StereoOutput o (len);
            e.processBlock (base.data(), o.ptrs, 2, len, 1.0f, 1.0f, 0.0f);
            e.stopRecordingAndPlay();
        };
        auto runTo = [] (TrackState& st, LoopEngine& e, int64_t targetPos, float gain, const MasterTimeline& tl)
        {
            std::vector<float> z (50, 0.0f);
            StereoOutput o (50);
            int guard = 0;
            while (st.playbackPos.load() != targetPos && guard++ < 100000)
                e.processBlock (z.data(), o.ptrs, 2, 50, 1.0f, gain, 0.0f, tl);
        };

        // ---- AUD-M3: overdub input is written `overdubShift` samples behind the playhead (wraps, ramps). ----
        {
            const int L = 1000, R = 30;
            MasterTimeline tl;
            tl.overdubShift = R;
            TrackState st; LoopEngine e (st);
            makeLoop (st, e, L, 0.0f);
            e.startOverdub();
            runTo (st, e, 0, 1.0f, tl);                    // playhead at the loop start; ramp-in settles (zeros in)
            // settle the punch-in envelope with a stretch of silence, then land exactly on position 0 again
            {
                std::vector<float> z (250, 0.0f); StereoOutput o (250);
                e.processBlock (z.data(), o.ptrs, 2, 250, 1.0f, 1.0f, 0.0f, tl);
            }
            runTo (st, e, 0, 1.0f, tl);
            assert (st.playbackPos.load() == 0);

            std::vector<float> ramp (100);
            for (int i = 0; i < 100; ++i) ramp[(size_t) i] = static_cast<float> (i + 1);
            StereoOutput o (100);
            e.processBlock (ramp.data(), o.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, tl);
            const float* d = e.getLoopBuffer().getReadPointer (0);
            // input sample k heard at playhead position k belongs at position k - R (mod L): the block wraps the seam.
            for (int k = 0; k < 100; ++k)
                assert (nearlyEqual (d[((k - R) % L + L) % L], static_cast<float> (k + 1)));
            // and nothing landed unshifted
            assert (nearlyEqual (d[R + 100], 0.0f));

            // Impulse lands R earlier than where it was played; without compensation it would be R late.
            TrackState st2; LoopEngine e2 (st2);
            makeLoop (st2, e2, L, 0.0f);
            e2.startOverdub();
            runTo (st2, e2, 0, 1.0f, MasterTimeline{});
            { std::vector<float> z (250, 0.0f); StereoOutput oo (250); e2.processBlock (z.data(), oo.ptrs, 2, 250, 1.0f, 1.0f, 0.0f); }
            runTo (st2, e2, 500, 1.0f, MasterTimeline{});
            std::vector<float> imp (100, 0.0f); imp[10] = 1.0f;
            StereoOutput o2 (100);
            e2.processBlock (imp.data(), o2.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, MasterTimeline{});
            assert (nearlyEqual (e2.getLoopBuffer().getSample (0, 510), 1.0f));       // shift 0: the old, late behaviour
            TrackState st3; LoopEngine e3 (st3);
            makeLoop (st3, e3, L, 0.0f);
            e3.startOverdub();
            runTo (st3, e3, 0, 1.0f, tl);
            { std::vector<float> z (250, 0.0f); StereoOutput oo (250); e3.processBlock (z.data(), oo.ptrs, 2, 250, 1.0f, 1.0f, 0.0f, tl); }
            runTo (st3, e3, 500, 1.0f, tl);
            StereoOutput o3 (100);
            e3.processBlock (imp.data(), o3.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, tl);
            assert (nearlyEqual (e3.getLoopBuffer().getSample (0, 510 - R), 1.0f));  // compensated: lines up with what was heard
            assert (nearlyEqual (e3.getLoopBuffer().getSample (0, 510), 0.0f));
        }

        // AUD-M3: punch-in and punch-out ramps stay continuous when the write position is shifted (including across the wrap).
        {
            const int L = 1000, R = 30;
            MasterTimeline tl; tl.overdubShift = R;
            TrackState st; LoopEngine e (st);
            makeLoop (st, e, L, 0.0f);
            runTo (st, e, 900, 1.0f, tl);                  // start the overdub close to the seam so the shifted write wraps
            e.startOverdub();
            std::vector<float> ones (100, 1.0f);
            StereoOutput o (100);
            for (int b = 0; b < 5; ++b)
                e.processBlock (ones.data(), o.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, tl);
            e.stopOverdub();
            for (int b = 0; b < 5; ++b)
                e.processBlock (ones.data(), o.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, tl);
            const float* d = e.getLoopBuffer().getReadPointer (0);
            float maxStep = 0.0f, peak = 0.0f;
            for (int i = 0; i < L; ++i)
            {
                maxStep = std::max (maxStep, std::fabs (d[i] - d[(i + 1) % L]));
                peak = std::max (peak, d[i]);
            }
            assert (maxStep < 2.0f / 240.0f);              // ramp slope is 1/240 per sample: no step anywhere, incl. the seam
            assert (peak > 0.99f && peak < 1.001f);        // a full-level layer in the middle
            // the layer started R samples before where the playhead was when the overdub began (900 - R = 870)
            assert (d[869] == 0.0f && d[871] > 0.0f);
        }

        // AUD-M3: undoing an overdub in progress does not fade the live input into the output (a shifted overdub never put it there).
        {
            const int L = 1000, R = 30;
            MasterTimeline tl; tl.overdubShift = R;
            TrackState st; LoopEngine e (st);
            makeLoop (st, e, L, 0.0f);
            runTo (st, e, 100, 1.0f, tl);
            e.startOverdub();
            std::vector<float> ones (100, 1.0f);
            StereoOutput o (100);
            e.processBlock (ones.data(), o.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, tl);
            e.undoOverdub();
            StereoOutput o2 (100);
            e.processBlock (ones.data(), o2.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, tl);
            for (int i = 0; i < 100; ++i)
                assert (std::fabs (o2.left[(size_t) i]) < 0.01f);
        }

        // ---- AUD-L1: mute / unmute and volume changes ramp across the block (no step, no zipper). ----
        {
            const int L = 20000;
            MasterTimeline tl;
            TrackState st; LoopEngine e (st);
            makeLoop (st, e, L, 0.5f);
            runTo (st, e, 2000, 1.0f, tl);                 // well past the head fade; gain 1 is the steady state
            auto step = [&] (int n, float gain)
            {
                StereoOutput o (n);
                e.processBlock (nullptr, o.ptrs, 2, n, 1.0f, gain, 0.0f, tl);
                return o.left;
            };
            auto maxDiff = [] (const std::vector<float>& a)
            {
                float m = 0.0f;
                for (size_t i = 1; i < a.size(); ++i) m = std::max (m, std::fabs (a[i] - a[i - 1]));
                return m;
            };
            auto steady = step (480, 1.0f);
            auto muting = step (480, 0.0f);                // mute toggle
            assert (std::fabs (muting.front() - steady.back()) < 0.005f);   // no step at the block boundary (old: 0.5)
            assert (maxDiff (muting) < 0.005f);
            assert (muting.back() < 0.002f);               // fully muted by the end of the block
            auto muted = step (480, 0.0f);
            assert (maxDiff (muted) == 0.0f && muted[100] == 0.0f);
            auto unmuting = step (480, 1.0f);              // unmute
            assert (std::fabs (unmuting.front()) < 0.005f && maxDiff (unmuting) < 0.005f);
            assert (std::fabs (unmuting.back() - 0.5f) < 0.002f);
            // Volume automation: 0.1 steps per 100-sample block would be a 0.05 step per boundary without smoothing.
            std::vector<float> all;
            for (float g : { 1.0f, 0.9f, 0.8f, 0.7f, 0.6f, 0.7f, 0.9f })
            {
                auto b = step (100, g);
                all.insert (all.end(), b.begin(), b.end());
            }
            assert (maxDiff (all) < 0.002f);
        }

        // AUD-L1: the first block of a fresh engine snaps to its gain (no fade-in from 0). Must fail without the snap.
        {
            TrackState st; LoopEngine e (st);
            e.prepare (48000.0, 512);
            std::vector<float> loop (20000, 0.5f);
            assert (e.installLoop (loop.data(), 20000, nullptr, 0));
            e.resume();
            StereoOutput o (512);
            e.processBlock (nullptr, o.ptrs, 2, 512, 1.0f, 0.8f, 0.0f);   // the very first block this engine ever processes
            assert (nearlyEqual (o.left[400], 0.4f, 1e-4f));               // snapped: without it ~0.31 (ramp 0 -> 0.8)
        }

        // AUD-M3: the overdub shift is latched when the overdub starts; a changed timeline value mid-overdub moves nothing.
        {
            const int L = 1000;
            MasterTimeline tl30; tl30.overdubShift = 30;
            MasterTimeline tl100; tl100.overdubShift = 100;
            TrackState st; LoopEngine e (st);
            makeLoop (st, e, L, 0.0f);
            e.startOverdub();
            runTo (st, e, 0, 1.0f, tl30);
            { std::vector<float> z (250, 0.0f); StereoOutput oo (250); e.processBlock (z.data(), oo.ptrs, 2, 250, 1.0f, 1.0f, 0.0f, tl30); }
            runTo (st, e, 500, 1.0f, tl30);
            std::vector<float> imp (100, 0.0f); imp[10] = 1.0f;
            StereoOutput o (100);
            e.processBlock (imp.data(), o.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, tl100);   // latency estimate jumped to 100 mid-overdub
            assert (nearlyEqual (e.getLoopBuffer().getSample (0, 510 - 30), 1.0f)); // still the latched 30
            assert (nearlyEqual (e.getLoopBuffer().getSample (0, 510 - 100), 0.0f));
            e.stopOverdub();
            { std::vector<float> z (250, 0.0f); StereoOutput oo (250); e.processBlock (z.data(), oo.ptrs, 2, 250, 1.0f, 1.0f, 0.0f, tl100); }
            e.startOverdub();                                                        // the next overdub uses the new value
            { std::vector<float> z (250, 0.0f); StereoOutput oo (250); e.processBlock (z.data(), oo.ptrs, 2, 250, 1.0f, 1.0f, 0.0f, tl100); }
            runTo (st, e, 500, 1.0f, tl100);
            StereoOutput o2 (100);
            e.processBlock (imp.data(), o2.ptrs, 2, 100, 1.0f, 1.0f, 0.0f, tl100);
            assert (nearlyEqual (e.getLoopBuffer().getSample (0, 510 - 100), 1.0f));
        }
    }

    // ---- AUD-L8: the output ceiling is transparent below the knee and never exceeds 0 dBFS above it. ----
    {
        for (float x : { 0.0f, 0.1f, -0.5f, 0.89f, -0.89f })
            assert (outputsafety::softCeiling (x) == x);               // bit-exact below ~ -1 dBFS
        float prev = 0.0f;
        for (int i = 0; i <= 4000; ++i)                                // monotonic, continuous, bounded
        {
            const float x = static_cast<float> (i) * 0.005f;           // up to 20x full scale
            const float y = outputsafety::softCeiling (x);
            assert (y <= 1.0f && y >= prev && y - prev < 0.006f);
            assert (outputsafety::softCeiling (-x) == -y);
            prev = y;
        }
        assert (outputsafety::softCeiling (std::numeric_limits<float>::quiet_NaN()) == 0.0f);
        assert (std::fabs (outputsafety::softCeiling (std::numeric_limits<float>::infinity())) <= 1.0f);
        // Four hot tracks summed: previously hard-clipped at the DAC, now bounded.
        float buf[3] = { 4 * 0.6f, -4 * 0.9f, 0.5f };
        float* ch[1] = { buf };
        outputsafety::apply (ch, 1, 3);
        assert (buf[0] <= 1.0f && buf[1] >= -1.0f && buf[2] == 0.5f);
    }

    // ---- AUD-M7: tone-chain latency joins the compensation (clamped to MAX_COMP_MS). ----
    {
        const double sr = 48000.0;
        assert (rcsync::compensationSamples (-1, 10.0, sr) == 480);
        assert (rcsync::compensationSamples (-1, 10.0, sr, 96) == 480 + 96);
        assert (rcsync::compensationSamples (300, 10.0, sr, 96) == 300 + 96);       // measured loopback + plugin
        {   // each component is clamped on its own: a huge plugin latency keeps the device part, and vice versa
            const int64_t cap = (int64_t) (sr * rcsync::MAX_COMP_MS / 1000.0);
            assert (rcsync::compensationSamples (-1, 10.0, sr, 100000) == 480 + cap);
            assert (rcsync::compensationSamples (-1, 90.0, sr, 96) == cap + 96);
            assert (rcsync::compensationSamples (100000, 10.0, sr, 100000) == 2 * cap);
        }
        assert (rcsync::compensationSamples (-1, 10.0, sr, -5) == 480);
    }

    std::printf ("LoopEngineTests: all checks passed\n");
    return 0;
}
