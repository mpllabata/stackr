#include "ToneSwitcher.h"

void ToneSwitcher::tick()
{
    if (busy || ! pending)
        return;

    const auto id = list.getCurrentId();
    const Tone* tone = id.isEmpty() ? nullptr : findTone (id);

    if (tone == nullptr || id == appliedId)
    {
        pending = false; // nothing (more) to do
        return;
    }

    if (quantizeToLoop)
    {
        const double ms = backend.msToMasterBoundary();
        // Fire early by the time the last switch stayed silent, so the new tone is audible AT the boundary.
        const double lead = lastSilentMs > 0.0 ? juce::jlimit (leadMs, 400.0, lastSilentMs) : leadMs;
        if (ms >= 0.0 && ms > lead)
            return; // keep waiting; fires on a later tick (a bit early if the poll is coarse)
    }

    busy = true;
    pending = false;
    const juce::String applying = id;
    const Tone copy = *tone;

    backend.applyTone (copy, [this, applying, copy] (bool ok, double silentMs)
    {
        busy = false;
        lastSilentMs = silentMs;
        if (ok)
            appliedId = applying;
        if (onApplied)
            onApplied (copy, ok, silentMs);

        // A newer request arrived while switching: tick() decides (and applies it without quantize wait
        // only if the boundary is near).
        pending = pending || (list.getCurrentId() != appliedId && ok);
        tick();
    });
}
