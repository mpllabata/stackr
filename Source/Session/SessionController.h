#pragma once

#include "SessionModel.h"
#include "SessionIO.h"
#include "../Audio/AudioEngine.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>

//==============================================================================
/**
    SessionController (M6) - orchestrates New / Open / Save / Save As between the engine, the file
    layer (SessionModel + SessionIO) and the UI (through Host callbacks implemented by MainComponent).

    MESSAGE THREAD ONLY. All dialogs are async (no modal loops). File work runs on one background
    thread; results hop back via MessageManager::callAsync guarded by a WeakReference.

    Audio safety (see docs/superpowers/specs/2026-10-24-sessions-design.md):
      - Save snapshots every loop on the message thread via LoopEngine::captureForSave (copy under
        bufferSwapLock; the audio thread only ever tryLocks), then writes WAVs on the worker.
      - Load decodes + resamples on the worker, then installs on the message thread into engines
        that were just cleared (LoopEngine::installLoop), tracks come up Stopped.
*/
class SessionController
{
public:
    struct UiState
    {
        int64_t masterLoopLength = 0;
        int     masterTrack = 0;
        juce::var groups;                         ///< GroupsConfig JSON object (void = default)
        juce::var tempo;                          ///< {state: TempoState JSON object, masterBars} (void = none)
        juce::var drums;                          ///< drums::DrumSettings JSON object (void = no drums; M14)
    };

    struct Host
    {
        std::function<UiState()> captureUi;       ///< SIDE-EFFECT FREE: also polled at 4 Hz for the dirty signature (APP-M3)
        std::function<void()> prepareForSave;     ///< optional: flush plug-in state etc. right before a save snapshot
        std::function<void()> clearAll;           ///< stop + clear every track, master length 0
        /** Called after buffers are installed: apply mixer, master length, groups, thumbnails, UI.
            `installed[i]` = track i now holds a loop. */
        std::function<void (const session::SessionModel&, const std::array<bool, session::NUM_TRACKS>&)> applyLoaded;
        std::function<void()> resetMixer;         ///< New: volumes 1, mute/solo off
        std::function<void (const juce::String&)> notice;      ///< short transient status line
        std::function<void()> stateChanged;       ///< title / dirty marker may need a refresh
        std::function<juce::String()> getToneId;  ///< optional (tones module); may be empty/unset
        std::function<bool (const juce::String&)> applyToneId;  ///< optional; false = no such tone
    };

    SessionController (AudioEngine& engineToUse, Host hostToUse);
    ~SessionController();

    void newSession();
    void openSession();
    void save();
    void saveAs();

    /** Quit gate: runs `quitNow` immediately if nothing is unsaved, else asks (Save / Don't Save / Cancel). */
    void requestQuit (std::function<void()> quitNow);

    /** Offer to reopen the last session (asks first; never loads audio without consent). */
    void offerReopenLast();

    /** Cheap, call ~4x/s from the UI timer: refreshes the dirty flag, fires Host::stateChanged on change. */
    void tick();

    bool isDirty() const noexcept { return dirty; }
    bool isBusy() const noexcept { return busy; }
    juce::String getDisplayName() const;     ///< "Untitled" or the bundle name
    juce::String getWindowTitle() const;     ///< "Stackr - name *"

    /** Pure helper (tested): bundle display name for a path. */
    static juce::String nameForFile (const juce::File& f);

private:
    UiState captureUi() const;
    juce::String computeSignature() const;
    bool anyLoopActive() const;
    void refreshDirty();

    void confirmDiscardThen (const juce::String& what, bool warnIfPlaying, std::function<void()> proceed);
    void saveThen (std::function<void (bool)> done);
    void chooseSaveFile (std::function<void (juce::File)> chosen);
    void saveTo (const juce::File& dest, std::function<void (bool)> done);
    void loadFrom (const juce::File& src, const juce::String& signatureAtStart);
    void finishLoad (session::LoadResult result, const juce::File& src, double targetRate, const juce::String& signatureAtStart);
    void applyLoad (session::LoadResult result, const juce::File& src);
    void finishOperation();                  ///< busy off + run a queued quit
    void doNew();
    void say (const juce::String& s) const { if (host.notice) host.notice (s); }
    void remember (const juce::File& f);
    static juce::File defaultLocation();

    AudioEngine& engine;
    Host host;

    juce::File currentFile;                 ///< empty = untitled
    juce::String savedSignature;
    juce::String lastSignature;
    juce::String loadedToneId;
    bool dirty = false;
    bool busy = false;
    std::function<void()> pendingQuit;      ///< quit requested while a save/load was running

    std::unique_ptr<juce::FileChooser> chooser;
    juce::ThreadPool pool { 1 };

    JUCE_DECLARE_WEAK_REFERENCEABLE (SessionController)
    JUCE_DECLARE_NON_COPYABLE (SessionController)
};
