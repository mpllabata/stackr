#pragma once

#include "LoopEngine.h"

#include <functional>
#include <string>

/** APP-M8: one-level "undo clear". MESSAGE THREAD ONLY.
    Delete/Backspace/pedal-hold/menu clear a track instantly (the right feel live), so instead of a confirmation the cleared
    loop is kept here and Cmd+Z / the Undo pedal brings it back. The window is short and context-bound so the Undo pedal can
    never resurrect an old clear: it closes after EXPIRY_MS, when another track is Armed/Recording/Overdubbing, or when the
    caller's `context` key changes (group switch, song switch, tempo change). Time is injected (ms) for tests. */
class ClearUndo
{
public:
    static constexpr double EXPIRY_MS = 30000.0;

    /** The "context" that must not change while an undo-clear is offered: live group, tempo state, active song. */
    static int64_t contextKey (int liveGroup, const std::string& tempoJson, const std::string& songId)
    {
        const auto h = std::hash<std::string>{} (tempoJson) * 31u + std::hash<std::string>{} (songId);
        return (int64_t) (h ^ ((size_t) (liveGroup + 2) << 56));
    }

    /** Clears `track` and keeps a copy of its finished loop (taken after the track is Empty, outside the spinlock).
        Returns true when something was kept. Always performs the clear. */
    bool clearAndKeep (LoopEngine& engine, int track, int64_t masterLength, int masterTrack, double nowMs, int64_t context)
    {
        discard();
        engine.clear (&snap);
        if (snap.loop.empty())
        {
            snap = {};
            return false;
        }
        trackIndex = track;
        savedMasterLength = masterLength;
        savedMasterTrack = masterTrack;
        capturedMs = nowMs;
        capturedContext = context;
        valid = true;
        return true;
    }

    /** Drops the kept loop when its window is over. Returns true while it is still usable. */
    bool refresh (double nowMs, int64_t context, bool otherTrackActive)
    {
        if (valid && (otherTrackActive || context != capturedContext || nowMs - capturedMs > EXPIRY_MS || nowMs < capturedMs))
            discard();
        return valid;
    }

    bool isValid() const noexcept { return valid; }
    int track() const noexcept { return trackIndex; }
    int64_t masterLength() const noexcept { return savedMasterLength; }
    int masterTrack() const noexcept { return savedMasterTrack; }

    /** Puts the loop back into the (Empty) track, Stopped at 0, if the window is still open. Always discards. */
    bool restore (LoopEngine& engine, double nowMs, int64_t context, bool otherTrackActive)
    {
        if (! refresh (nowMs, context, otherTrackActive))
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
    double capturedMs = 0.0;
    int64_t capturedContext = 0;
};
