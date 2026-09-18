#pragma once

#include "PedalGestureRecognizer.h"

/**
    PedalAction - a fully-resolved pedal gesture, aimed at a specific track.
    Produced by a PedalScheme from a raw (button index, gesture) pair.
*/
struct PedalAction
{
    PedalGesture gesture;
    int trackIndex;
};
