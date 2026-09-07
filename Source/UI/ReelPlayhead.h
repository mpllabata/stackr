#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../Audio/LoopEngine.h"

//==============================================================================
/**
    ReelPlayhead - Circular reel-shaped playhead, the signature per-track
    element of the Tape Deck design (spec section 6).

    Shows: track number (centred, New York), a state-coloured outline, a
    segmented inner ring suggesting reel spokes, and (for Playing/Overdubbing)
    a filled sweep arc showing this track's own position -- independent of
    every other track's reel (see spec section 6 / plan Global Constraints:
    no shared cursor across differing loop-length multiples).

    All calls are message-thread only.
*/
class ReelPlayhead : public juce::Component
{
public:
    explicit ReelPlayhead (int trackNumberToShow);

    /** progressFraction in [0,1); ignored for states without a position. */
    void setState (LoopState state, float progressFraction);

    void paint (juce::Graphics& g) override;

private:
    int trackNumber;
    LoopState currentState = LoopState::Empty;
    float progress = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReelPlayhead)
};
