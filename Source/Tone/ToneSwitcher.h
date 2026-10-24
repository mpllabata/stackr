#pragma once

#include "ToneLibrary.h"
#include "ToneList.h"

#include <functional>

//==============================================================================
/** What the switcher needs from the outside world; tests fake it, the app adapts InputPluginChain/AudioEngine. */
class ToneSwitchBackend
{
public:
    virtual ~ToneSwitchBackend() = default;
    /** Applies `tone` and calls done() (possibly synchronously) on the message thread when it is audible again. */
    virtual void applyTone (const Tone& tone, std::function<void (bool ok, double silentMs)> done) = 0;
    /** Milliseconds to the next master-loop boundary; < 0 when there is no running master loop. */
    virtual double msToMasterBoundary() const = 0;
};

//==============================================================================
/**
    ToneSwitcher -- sequences tone changes. The ToneList's current index is the *requested* tone
    (updates instantly, so the UI and rapid pedal taps feel immediate); the switcher applies it:
      - one switch at a time (a request during a switch is coalesced: last one wins, applied right after);
      - optional quantize: wait until the master loop boundary is within `leadMs` (default: on the
        boundary minus the mute ramp so the dip lands on it); no master loop -> applies immediately;
      - a failed apply is reported and retried never (the requested tone still shows; status explains).
    Drive tick() from a message-thread timer while isBusy() or hasPending(). Message thread only.
*/
class ToneSwitcher
{
public:
    ToneSwitcher (ToneSwitchBackend& b, ToneList& l, std::function<const Tone* (const juce::String&)> lookup)
        : backend (b), list (l), findTone (std::move (lookup)) {}

    bool quantizeToLoop = false;
    double leadMs = 12.0;

    /** Pedal / UI entry points: move the requested position, then arm an apply. */
    bool next()  { return moved (list.next()); }
    bool prev()  { return moved (list.prev()); }
    bool first() { return moved (list.first()); }
    bool goTo (int i) { return moved (list.goTo (i)); }
    /** Re-applies the current tone even if already applied (e.g. after Update/rename). */
    void requestReapply() { appliedId = {}; pending = true; tick(); }

    void tick();

    bool isBusy() const noexcept { return busy; }
    bool hasPending() const noexcept { return pending; }
    double getLastSilentMs() const noexcept { return lastSilentMs; }
    const juce::String& getAppliedId() const noexcept { return appliedId; }
    /** Marks the live sound as already being this tone (e.g. after Save tone), without applying. */
    void setApplied (const juce::String& id) { appliedId = id; pending = false; }

    /** Called after every apply attempt (message thread). */
    std::function<void (const Tone&, bool ok, double silentMs)> onApplied;

private:
    bool moved (bool changed)
    {
        if (changed) { pending = true; tick(); }
        return changed;
    }

    ToneSwitchBackend& backend;
    ToneList& list;
    std::function<const Tone* (const juce::String&)> findTone;

    bool busy = false, pending = false;
    juce::String appliedId;
    double lastSilentMs = 0.0;
};
