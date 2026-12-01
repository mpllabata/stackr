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
    /** True while any loop track is Armed/Recording: the switch's mute dip would be recorded
        into the loop seam (loop input = chain output). Overdubbing is deliberately NOT included, so the switcher holds the switch until this is false. */
    virtual bool recordingActive() const { return false; }
};

//==============================================================================
/**
    ToneSwitcher -- sequences tone changes. The ToneList's current index is the *requested* tone
    (updates instantly, so the UI and rapid pedal taps feel immediate); the switcher applies it:
      - one switch at a time (a request during a switch is coalesced: last one wins, applied right after);
      - optional quantize: wait until the master loop boundary is within `leadMs` (default: on the
        boundary minus the mute ramp so the dip lands on it); no master loop -> applies immediately;
      - a switch is held (still pending, "queued") while backend.recordingActive(), then applied once the
        recording closes (the mute dip must never be captured into a loop);
      - a switch that hangs is retried a bounded number of times by the watchdog, then given up on (onGaveUp);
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
    /** A switch that has not completed after this long is abandoned (its late completion is ignored), so a
        lost callback can never leave pedal tone switching dead. Reloads can take seconds: keep it generous. */
    double watchdogMs = 20000.0;
    /** After this many watchdog expiries in a row (APP-L5) the switcher stops re-applying and reports onGaveUp once. */
    int maxWatchdogRetries = 2;
    std::function<double()> clockMs = [] { return juce::Time::getMillisecondCounterHiRes(); };

    /** Pedal / UI entry points: move the requested position, then arm an apply. */
    bool next()  { return moved (list.next()); }
    bool prev()  { return moved (list.prev()); }
    bool first() { return moved (list.first()); }
    bool goTo (int i) { return moved (list.goTo (i)); }
    /** Re-applies the current tone even if already applied (e.g. after Update/rename). */
    void requestReapply() { appliedId = {}; userRequested(); pending = true; tick(); }
    /** The list's current tone changed behind the switcher's back (menu edit): make the sound follow. */
    void requestCurrent() { userRequested(); pending = true; tick(); }
    /** True after the watchdog gave up on the requested tone (cleared by the next request or a successful apply). */
    bool hasGivenUp() const noexcept { return gaveUp; }

    void tick();

    bool isBusy() const noexcept { return busy; }
    bool hasPending() const noexcept { return pending; }
    /** True while a requested switch is held back because a recording is in progress. */
    bool isDeferred() const noexcept { return deferred; }
    double getLastSilentMs() const noexcept { return lastSilentMs; }
    const juce::String& getAppliedId() const noexcept { return appliedId; }
    /** Marks the live sound as already being this tone (e.g. after Save tone), without applying. */
    void setApplied (const juce::String& id) { appliedId = id; pending = false; }

    /** Called after every apply attempt (message thread). */
    std::function<void (const Tone&, bool ok, double silentMs)> onApplied;
    /** Called once when the watchdog gives up on `tone` (the plugin is not responding). */
    std::function<void (const Tone&)> onGaveUp;

private:
    bool moved (bool changed)
    {
        if (changed) { userRequested(); pending = true; tick(); }
        return changed;
    }

    void userRequested() { watchdogRetries = 0; gaveUp = false; }

    ToneSwitchBackend& backend;
    ToneList& list;
    std::function<const Tone* (const juce::String&)> findTone;

    bool busy = false, pending = false, deferred = false, gaveUp = false;
    int watchdogRetries = 0;
    unsigned epoch = 0;
    double busySinceMs = 0.0;
    double lastBoundaryMs = -1.0; // previous poll while armed; a rise means the boundary just wrapped
    juce::String appliedId;
    double lastSilentMs = 0.0;
};
