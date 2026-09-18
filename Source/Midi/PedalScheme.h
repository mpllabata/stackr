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

    /**
        Which track's LoopState should decide whether a tap on this button
        needs double-tap disambiguation right now (see
        PedalGestureRecognizer's shouldDisambiguate). For PerTrackScheme
        this is simply the button's own track.
    */
    virtual int trackForDisambiguation (int buttonIndex) const = 0;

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
    int trackForDisambiguation (int buttonIndex) const override
    {
        return buttonIndex;
    }

    PedalAction resolve (int buttonIndex, PedalGesture gesture) const override
    {
        return { gesture, buttonIndex };
    }
};
