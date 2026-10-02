#include "ReelPlayhead.h"
#include "Theme.h"
#include <cmath>

//==============================================================================
ReelPlayhead::ReelPlayhead (int trackNumberToShow)
    : trackNumber (trackNumberToShow)
{
    setInterceptsMouseClicks (false, false);
}

void ReelPlayhead::setState (LoopState state, float progressFraction)
{
    if (state == currentState && std::abs (progressFraction - progress) < 0.001f)
        return;

    if (state != currentState)
    {
        fromColour = displayedColour;
        toColour = miggy::theme::stateColour (state);

        // NOTE: juce_animation's Easings class has no createEaseInOutSine();
        // the closest available easing is createEaseInOut() (a cubic-bezier
        // ease-in-out), used here instead.
        colourAnimator = juce::ValueAnimatorBuilder{}
            .withEasing (juce::Easings::createEaseInOut())
            .withDurationMs (150.0)
            .withValueChangedCallback ([this] (float alpha)
            {
                displayedColour = miggy::theme::interpolate (fromColour, toColour, alpha);
                repaint();
            })
            .build();

        animatorUpdater.addAnimator (colourAnimator);
        colourAnimator.start();
    }

    currentState = state;
    // Rotation reads position directly -- no easing/animator needed here,
    // it already moves continuously via the 60fps timer poll.
    progress = progressFraction;
    repaint();
}

void ReelPlayhead::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat().reduced (2.0f);
    const float diameter = juce::jmin (bounds.getWidth(), bounds.getHeight());
    bounds = bounds.withSizeKeepingCentre (diameter, diameter);

    const auto colour = displayedColour;

    // Outer state-coloured outline
    g.setColour (colour);
    g.drawEllipse (bounds, currentState == LoopState::Recording ? 3.0f : 1.5f);

    // Segmented inner ring (reel spokes), dim
    g.setColour (colour.withAlpha (0.35f));
    juce::Path spokes;
    const auto centre = bounds.getCentre();
    const float spokeR = diameter * 0.32f;
    for (int i = 0; i < 6; ++i)
    {
        const float a0 = juce::MathConstants<float>::twoPi * (float) i / 6.0f;
        const float a1 = a0 + juce::MathConstants<float>::twoPi / 12.0f;
        spokes.addCentredArc (centre.x, centre.y, spokeR, spokeR, 0.0f, a0, a1, true);
    }
    g.strokePath (spokes, juce::PathStrokeType (1.5f));

    // Position sweep for Playing/Overdubbing -- independent per track
    if (currentState == LoopState::Playing || currentState == LoopState::Overdubbing)
    {
        juce::Path sweep;
        const float sweepR = diameter * 0.5f - 3.0f;
        sweep.addCentredArc (centre.x, centre.y, sweepR, sweepR, 0.0f, 0.0f,
                             progress * juce::MathConstants<float>::twoPi, true);
        g.setColour (colour);
        g.strokePath (sweep, juce::PathStrokeType (2.5f, juce::PathStrokeType::curved,
                                                   juce::PathStrokeType::rounded));
    }

    // Track number, centred
    g.setColour (currentState == LoopState::Empty ? miggy::theme::fgDisabled : miggy::theme::fgPrimary);
    g.setFont (miggy::theme::displayFont (diameter * 0.42f, true));
    g.drawText (juce::String (trackNumber), bounds, juce::Justification::centred);
}
