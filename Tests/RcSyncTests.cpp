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
    assert (playPosAfterSyncedRecord (210, 200) == 10);   // snapped down: 10 samples into the loop
    assert (playPosAfterSyncedRecord (150, 200) == 150);  // snapped up: silence tail still to play
    assert (playPosAfterSyncedRecord (200, 200) == 0);
    assert (playPosAfterSyncedRecord (5, 0) == 0);
    assert (alignedPlayPos (250, 200) == 50);
    assert (alignedPlayPos (250, 0) == 0);

    std::printf ("RcSyncTests: all checks passed\n");
    return 0;
}
