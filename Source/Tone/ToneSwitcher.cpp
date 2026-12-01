#include "ToneSwitcher.h"

void ToneSwitcher::tick()
{
    if (busy && clockMs() - busySinceMs > watchdogMs)
    {
        // The completion never came: forget it (a late one is ignored via the epoch) and unblock.
        ++epoch;
        busy = false;
        appliedId = {};     // we no longer know what the chain is playing

        if (++watchdogRetries > maxWatchdogRetries)
        {
            // APP-L5: give up after a bounded number of retries, with ONE message, instead of re-applying forever.
            pending = false;
            gaveUp = true;
            if (onGaveUp)
                if (const Tone* t = findTone (list.getCurrentId()))
                    onGaveUp (*t);
        }
        else
        {
            pending = true;     // re-apply the requested tone
            if (onApplied)
                if (const Tone* t = findTone (list.getCurrentId()))
                    onApplied (*t, false, 0.0);
        }
    }

    if (busy || ! pending)
        return;

    const auto id = list.getCurrentId();
    const Tone* tone = id.isEmpty() ? nullptr : findTone (id);

    if (tone == nullptr || id == appliedId)
    {
        pending = false; // nothing (more) to do
        deferred = false;
        lastBoundaryMs = -1.0;
        return;
    }

    if (backend.recordingActive())
    {
        deferred = true;       // hold until the recording closes; the timer keeps ticking while pending
        lastBoundaryMs = -1.0;
        return;
    }
    deferred = false;

    if (quantizeToLoop)
    {
        const double ms = backend.msToMasterBoundary();
        // Fire early by the time the last switch stayed silent, so the new tone is audible AT the boundary.
        const double lead = lastSilentMs > 0.0 ? juce::jlimit (leadMs, 400.0, lastSilentMs) : leadMs;
        const bool wrapped = ms >= 0.0 && lastBoundaryMs >= 0.0 && ms > lastBoundaryMs; // missed it (stall): go now
        lastBoundaryMs = ms;

        if (ms >= 0.0 && ms > lead && ! wrapped)
            return; // keep waiting
    }

    lastBoundaryMs = -1.0;
    busy = true;
    pending = false;
    busySinceMs = clockMs();
    const unsigned myEpoch = ++epoch;
    const juce::String applying = id;
    const Tone copy = *tone;

    backend.applyTone (copy, [this, applying, copy, myEpoch] (bool ok, double silentMs)
    {
        if (myEpoch != epoch)
            return; // abandoned by the watchdog

        busy = false;
        lastSilentMs = ok ? silentMs : lastSilentMs;
        if (ok)
        {
            appliedId = applying;
            watchdogRetries = 0;
            gaveUp = false;
        }
        if (onApplied)
            onApplied (copy, ok, silentMs);

        // A newer request may have arrived while switching (pending stays set): tick() decides.
        tick();
    });
}
