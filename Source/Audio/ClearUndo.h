#pragma once

#include "LoopEngine.h"

/** APP-M8: one-level "undo clear". MESSAGE THREAD ONLY.
    Delete/Backspace/pedal-hold/menu clear a track instantly (the right feel live), so instead of a confirmation the cleared
    loop is kept here and Cmd+Z / the Undo pedal brings it back. It is dropped as soon as anything is recorded, the master
    is re-established, a session is loaded or the device restarts (MainComponent::dropClearUndo). */
class ClearUndo
{
public:
    /** Copies the track's finished loop (+ undo layer) BEFORE it is cleared. Returns false (nothing kept) when there is no
        loop to protect (Empty/Armed/Recording or length 0). masterLength/masterTrack are the master BEFORE the clear. */
    bool capture (LoopEngine& engine, int track, int64_t masterLength, int masterTrack)
    {
        discard();
        const auto st = engine.getState();
        if (st != LoopState::Playing && st != LoopState::Overdubbing && st != LoopState::Stopped)
            return false;
        if (engine.getLoopLengthSamples() <= 0 || ! engine.captureForSave (snap))
            return false;
        if (snap.loop.empty())
            return false;
        trackIndex = track;
        savedMasterLength = masterLength;
        savedMasterTrack = masterTrack;
        valid = true;
        return true;
    }

    bool isValid() const noexcept { return valid; }
    int track() const noexcept { return trackIndex; }
    int64_t masterLength() const noexcept { return savedMasterLength; }
    int masterTrack() const noexcept { return savedMasterTrack; }

    /** Puts the loop back into the (Empty) track, Stopped at 0. Always discards. */
    bool restore (LoopEngine& engine)
    {
        if (! valid)
            return false;
        const bool ok = engine.getState() == LoopState::Empty
                        && engine.installLoop (snap.loop.data(), (int64_t) snap.loop.size(),
                                               snap.undo.empty() ? nullptr : snap.undo.data(), snap.phaseOrigin);
        discard();
        return ok;
    }

    void discard()
    {
        valid = false;
        snap = {};
        trackIndex = -1;
        savedMasterLength = 0;
        savedMasterTrack = 0;
    }

private:
    LoopEngine::SaveSnapshot snap;
    bool valid = false;
    int trackIndex = -1;
    int64_t savedMasterLength = 0;
    int savedMasterTrack = 0;
};
