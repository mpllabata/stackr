#pragma once

#include "../Audio/LoopEngine.h"   // LoopState only

/**
    PedalDoubleTapPlan - what a pedal DoubleTap must do, given the track's
    state BEFORE the first tap of the pair.

    Act-on-press means the first Tap has already changed the track by the time
    the DoubleTap arrives. The end result must equal what the old (delay-the-tap)
    DoubleTap action did from the original state: "stop the track". So revert
    whatever the first tap did that is incompatible, then stop if appropriate.

      state before   first tap did        revert                  then stop()?   end state
      -------------  -------------------  ----------------------  -------------  ---------
      Empty          start recording      cancel recording        no             Empty
      Recording      close loop -> Play   none (non-destructive)  no             Playing
      Playing        start overdub        discard overdub layer   yes            Stopped
      Overdubbing    end overdub -> Play  none (layer is kept)    yes            Stopped
      Stopped        resume -> Playing    none                    yes            Stopped

    Old behaviour only produced a DoubleTap from Playing/Overdubbing (other
    states never delayed a tap). Empty/Recording/Stopped rows are new and chosen
    to be the least destructive equivalent: Empty -> Empty (a stray double stomp
    leaves no phantom 0.3 s loop), Recording -> keep the just-closed loop
    (AMBIGUOUS: could also be read as "stop"), Stopped -> stays Stopped.

    Pure function; the caller still guards against the live state having
    changed in between (keyboard/mouse).
*/
struct PedalDoubleTapPlan
{
    enum class Revert { None, CancelRecording, CancelOverdub };

    Revert revert = Revert::None;
    bool stopAfter = false;

    static PedalDoubleTapPlan forStateBeforeFirstTap (LoopState before) noexcept
    {
        switch (before)
        {
            case LoopState::Empty:       return { Revert::CancelRecording, false };
            case LoopState::Recording:   return { Revert::None,            false };
            case LoopState::Playing:     return { Revert::CancelOverdub,   true  };
            case LoopState::Overdubbing: return { Revert::None,            true  };
            case LoopState::Stopped:     return { Revert::None,            true  };
            // First tap cancelled the queued start (-> Empty); a double-tap there changes nothing more.
            case LoopState::Armed:       return { Revert::None,            false };
        }
        return {};
    }
};
