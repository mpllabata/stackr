#include "../Source/Audio/RcSync.h"

#include <cassert>
#include <cstdio>

int main()
{
    using namespace rcsync;

    // ---- boundary math ----
    assert (phaseOf (250, 100) == 50);
    assert (phaseOf (250, 0) == 0);
    assert (samplesToNextBoundary (0, 100) == 0);      // on a boundary
    assert (samplesToNextBoundary (100, 100) == 0);
    assert (samplesToNextBoundary (1, 100) == 99);
    assert (samplesToNextBoundary (250, 100) == 50);
    assert (samplesToNextBoundary (5, 0) == 0);        // no master

    // ---- grace / compensation helpers ----
    assert (graceSamples (48000.0) == 3840);
    assert (compensationSamples (-1, 0.0, 48000.0) == 0);
    assert (compensationSamples (-1, 10.0, 48000.0) == 480);
    assert (compensationSamples (300, 10.0, 48000.0) == 300);        // measured wins
    assert (compensationSamples (99999, 10.0, 48000.0) == 1920);     // capped at 40 ms
    assert (compensationSamples (0, -5.0, 48000.0) == 0);

    // ---- planStart ----
    MasterTimeline tl;
    tl.masterLength = 1000;
    tl.running = true;

    tl.clock = 300;                                   // mid-bar, far from the last boundary
    assert (planStart (tl, 80, 200) == 700);          // wait for the next boundary
    tl.compensationSamples = 10;
    assert (planStart (tl, 80, 200) == 710);          // shifted by latency compensation
    tl.compensationSamples = 0;

    tl.clock = 2000;                                  // exactly on a boundary
    assert (planStart (tl, 80, 200) == 0);

    tl.clock = 2030;                                  // 30 samples late, within grace
    assert (planStart (tl, 80, 200) == -30);          // backfill 30
    assert (planStart (tl, 80, 20) == 970);           // not enough history -> next boundary
    tl.compensationSamples = 10;
    assert (planStart (tl, 80, 200) == -20);          // start = boundary + comp
    tl.compensationSamples = 40;
    assert (planStart (tl, 80, 0) == 10);             // comp beyond the press: still in the future, no history needed
    tl.compensationSamples = 0;

    tl.clock = 2081;                                  // just outside grace
    assert (planStart (tl, 80, 200) == 919);

    tl.clock = 2999;
    assert (planStart (tl, 80, 200) == 1);            // press just before the boundary

    tl.running = false;                               // nothing playing: start immediately
    assert (planStart (tl, 80, 200) == 0);
    tl.running = true;
    tl.masterLength = 0;                              // no master: free recording
    assert (planStart (tl, 80, 200) == 0);

    // ---- playhead after a synced record / on resume ----
    assert (phasedPlayPos (250, 0, 200) == 50);
    assert (phasedPlayPos (250, 0, 0) == 0);
    assert (phasedPlayPos (250, 100, 200) == 150);
    assert (phasedPlayPos (50, 100, 200) == 150);         // negative wraps
    // 2x loop (len 200, master 100) that started on the odd cycle (origin 100): at the next
    // master boundary (clock 300) it must be at index 200 % 200 = 0 -> half a loop from clock%len.
    assert (phasedPlayPos (300, 100, 200) == 0);
    assert (phasedPlayPos (200, 100, 200) == 100);

    // ---- nominalBoundary ----
    tl.masterLength = 1000; tl.running = true; tl.clock = 2030; tl.compensationSamples = 10;
    assert (nominalBoundary (tl, planStart (tl, 80, 200)) == 2000);   // grace path
    tl.clock = 300;
    assert (nominalBoundary (tl, planStart (tl, 80, 200)) == 1000);   // wait path
    tl.running = false; tl.clock = 0;
    assert (nominalBoundary (tl, planStart (tl, 80, 200)) == 0);

    std::printf ("RcSyncTests: all checks passed\n");
    return 0;
}
