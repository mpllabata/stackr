// Pure tests for the deck UI motion helpers (Source/UI/deck/Motion.h): AnimatedValue and the playhead
// PositionInterpolator, simulated against a block-quantised "audio thread" and a jittery display clock.
#include "Motion.h"
#include <cassert>
#include <cstdio>
#include <random>

using namespace miggy::deck;

static void testAnimatedValue()
{
    AnimatedValue v (0.0f);
    v.setTarget (1.0f, 10.0, 0.15);
    assert (v.isRunning());
    v.update (10.0);
    assert (v.value() < 0.01f);
    v.update (10.075);
    assert (v.value() > 0.5f && v.value() < 1.0f);     // ease-out: past halfway at half time
    v.update (10.2);
    assert (v.value() == 1.0f && ! v.isRunning());
    // retarget mid-flight continues from the current value (no jump)
    v.setTarget (0.0f, 20.0, 0.2);
    v.update (20.1);
    const float mid = v.value();
    v.setTarget (1.0f, 20.1, 0.2);
    v.update (20.1);
    assert (std::abs (v.value() - mid) < 1e-4f);
}

// Simulates playback of a loop: audio publishes position once per `block` samples; the display samples at
// ~60 Hz with +-1.5 ms jitter. Returns the worst deviation (in pixels on a 1000 px lane) of the smoothed
// position from the ideal one, and the worst frame-to-frame step deviation from the ideal step.
static void runSim (int block, double sr, double& worstErrPx, double& worstStepPx)
{
    const std::int64_t len = (std::int64_t) (sr * 10.0);
    PositionInterpolator pi;
    std::mt19937 rng (7);
    std::uniform_real_distribution<double> jit (-0.0015, 0.0015);

    double t = 0.0;
    double prev = -1.0;
    worstErrPx = worstStepPx = 0.0;
    const double idealStepPx = (1.0 / 60.0) * 1000.0 / 10.0;     // 1000 px = 10 s
    for (int f = 0; f < 60 * 30; ++f)
    {
        t += 1.0 / 60.0;
        const double now = t + jit (rng);
        const std::int64_t truePos = (std::int64_t) std::fmod (now * sr, (double) len);
        const std::int64_t observed = (truePos / block) * block;         // block-quantised publication
        const double p = pi.update (observed, len, sr, now, true);
        const double px = p / (double) len * 1000.0;
        if (f > 30)
        {
            double err = std::abs (px - truePos / (double) len * 1000.0);
            if (err > 500.0) err = 1000.0 - err;                          // wrap
            worstErrPx = std::max (worstErrPx, err);
            double step = px - prev;
            if (step < -500.0) step += 1000.0;
            worstStepPx = std::max (worstStepPx, std::abs (step - idealStepPx));
        }
        prev = px;
    }
}

static void testInterpolator()
{
    for (int block : { 64, 256, 512, 1024 })
    {
        double err = 0, step = 0;
        runSim (block, 48000.0, err, step);
        std::printf ("block %4d: worst position error %.2f px, worst step deviation %.2f px (ideal step %.2f px)\n",
                     block, err, step, 100.0 / 6.0 / 10.0 * 6.0);
        assert (err < 0.5 * block / 48000.0 * 100.0 + 1.5);   // within ~half a block plus 1.5 px
        assert (step < 1.0);                                   // no visible stutter: < 1 px deviation per frame
    }

    // snap on stop / length change / long gap
    PositionInterpolator pi;
    pi.update (1000, 48000, 48000.0, 1.0, true);
    assert (pi.update (5000, 48000, 48000.0, 1.016, false) == 5000.0);
    assert (pi.update (100, 96000, 48000.0, 1.03, true) == 100.0);
    assert (pi.update (200, 96000, 48000.0, 5.0, true) == 200.0);
}

int main()
{
    testAnimatedValue();
    testInterpolator();
    std::puts ("DeckMotionTests passed");
    return 0;
}
