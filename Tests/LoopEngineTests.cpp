#include "../Source/Audio/LoopEngine.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cmath>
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
}

int main()
{
    // ---- Record then play back: exact sample values round-trip. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0, 512);
        engine.startRecording();

        std::vector<float> input = { 0.1f, 0.2f, 0.3f, 0.4f };
        StereoOutput out (4);
        engine.processBlock (input.data(), out.ptrs, 2, 4, /*inputGain*/1.0f, /*monitorGain*/0.0f);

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
        engine.processBlock (nullptr, playOut.ptrs, 2, 4, 1.0f, 0.0f);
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
        engine.prepare (48000.0, 512);
        engine.startRecording();

        std::vector<float> input = { 1.0f, 2.0f, 3.0f, 4.0f };
        StereoOutput recOut (4);
        engine.processBlock (input.data(), recOut.ptrs, 2, 4, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        // Ask for 6 samples from a 4-sample loop: expect [1,2,3,4,1,2], playbackPos ends at 2.
        StereoOutput out (6);
        engine.processBlock (nullptr, out.ptrs, 2, 6, 1.0f, 0.0f);
        const float expected[6] = { 1.0f, 2.0f, 3.0f, 4.0f, 1.0f, 2.0f };
        for (int i = 0; i < 6; ++i)
            assert (nearlyEqual (out.left[(size_t) i], expected[(size_t) i]));
        assert (state.playbackPos.load() == 2);
    }

    // ---- Overdub mixing, no wrap: loopBuf and output both get orig + input*gain. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0, 512);
        engine.startRecording();

        std::vector<float> base = { 1.0f, 1.0f, 1.0f, 1.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        engine.startOverdub();
        assert (engine.getState() == LoopState::Overdubbing);

        std::vector<float> overdub = { 0.5f, -0.5f, 1.0f, 2.0f };
        StereoOutput out (4);
        engine.processBlock (overdub.data(), out.ptrs, 2, 4, /*inputGain*/0.5f, 0.0f);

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
        engine.prepare (48000.0, 512);
        engine.startRecording();

        std::vector<float> base = { 10.0f, 20.0f, 30.0f, 40.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();
        engine.startOverdub();

        // 5 input samples over a 4-sample loop: chunk1 = indices 0..3, chunk2 wraps
        // to index 0 for the 5th sample -- index 0 gets input[0] AND input[4].
        std::vector<float> overdub = { 1.0f, 2.0f, 3.0f, 4.0f, 100.0f };
        StereoOutput out (5);
        engine.processBlock (overdub.data(), out.ptrs, 2, 5, /*inputGain*/1.0f, 0.0f);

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
            engine.prepare (48000.0, 512);
            arrange (engine);

            StereoOutput out (2);
            out.fill (0.1f); // non-zero, to prove monitor mix ADDS rather than overwrites
            engine.processBlock (input.data(), out.ptrs, 2, 2, /*inputGain*/1.0f, /*monitorGain*/2.0f);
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
            e.processBlock (zero.data(), dummy.ptrs, 2, 4, 1.0f, 0.0f);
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
            e.processBlock (zero.data(), dummy.ptrs, 2, 4, 1.0f, 0.0f);
            e.stopRecordingAndPlay();
            e.startOverdub();
        }), overdubExpected)); // Overdubbing
    }

    // ---- Layer snapshot lifecycle: capture on stop-record, on stop-overdub,
    // pop on undo, restore on redo. ----
    {
        TrackState state;
        LoopEngine engine (state);
        engine.prepare (48000.0, 512);
        engine.startRecording();

        std::vector<float> base = { 5.0f, 6.0f, 7.0f, 8.0f };
        StereoOutput recOut (4);
        engine.processBlock (base.data(), recOut.ptrs, 2, 4, 1.0f, 0.0f);
        engine.stopRecordingAndPlay();

        assert (engine.getLayerSnapshots().size() == 1);
        assert (nearlyEqual (engine.getLayerSnapshots()[0].getSample (0, 0), 5.0f));

        engine.startOverdub();
        std::vector<float> overdub = { 1.0f, 1.0f, 1.0f, 1.0f };
        StereoOutput odOut (4);
        engine.processBlock (overdub.data(), odOut.ptrs, 2, 4, 1.0f, 0.0f);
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

    std::printf ("LoopEngineTests: all checks passed\n");
    return 0;
}
