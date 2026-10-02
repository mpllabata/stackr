#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_animation/juce_animation.h>
#include "../Audio/LoopEngine.h"
#include "Theme.h"

//==============================================================================
/**
    ReelPlayhead - Circular reel-shaped playhead, the signature per-track
    element of the Tape Deck design (spec section 6).

    Shows: track number (centred, New York), a state-coloured outline, a
    segmented inner ring suggesting reel spokes, and (for Playing/Overdubbing)
    a stroked sweep arc showing this track's own position -- independent of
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

    // Message-thread-only colour crossfade for state changes. The
    // VBlankAnimatorUpdater is required to actually advance colourAnimator --
    // a juce::Animator built via ValueAnimatorBuilder does nothing on its own
    // until something calls Animator::update() periodically; VBlankAnimatorUpdater
    // does that in sync with this component's display refresh.
    juce::VBlankAnimatorUpdater animatorUpdater { this };
    // juce::Animator has no default constructor; seed with an idle,
    // never-started placeholder Animator until the first real state change.
    juce::Animator colourAnimator { juce::ValueAnimatorBuilder{}.build() };
    juce::Colour   displayedColour = miggy::theme::stateEmpty;
    juce::Colour   fromColour = miggy::theme::stateEmpty;
    juce::Colour   toColour = miggy::theme::stateEmpty;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReelPlayhead)
};
