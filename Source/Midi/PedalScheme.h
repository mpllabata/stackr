#pragma once

#include "PedalAction.h"
#include "PedalGestureRecognizer.h"

/**
    PedalScheme - decides what a gesture on a given physical pedal button
    means. This is the seam that lets a future alternate button layout
    (e.g. one button dedicated to track navigation, another to preset
    cycling -- see the design doc) replace PerTrackScheme without touching
    MIDI parsing or gesture-timing code.
*/
class PedalScheme
{
public:
    virtual ~PedalScheme() = default;

    /** Resolve a recognized gesture on this button into a concrete action. */
    virtual PedalAction resolve (int buttonIndex, PedalGesture gesture) const = 0;
};

/**
    PerTrackScheme - the v1 mapping: button N always targets track N, for
    every gesture.
*/
class PerTrackScheme : public PedalScheme
{
public:
    PedalAction resolve (int buttonIndex, PedalGesture gesture) const override
    {
        return { gesture, buttonIndex };
    }
};
