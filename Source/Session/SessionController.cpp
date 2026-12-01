#include "SessionController.h"

using session::NUM_TRACKS;

namespace
{
constexpr const char* kLastSessionKey = "lastSessionPath";
}

//==============================================================================
SessionController::SessionController (AudioEngine& e, Host h)
    : engine (e), host (std::move (h))
{
    savedSignature = lastSignature = computeSignature();
}

SessionController::~SessionController()
{
    pool.removeAllJobs (true, 20000);
}

//==============================================================================
juce::String SessionController::nameForFile (const juce::File& f)
{
    return f == juce::File() ? juce::String ("Untitled") : f.getFileNameWithoutExtension();
}

juce::String SessionController::getDisplayName() const { return nameForFile (currentFile); }

juce::String SessionController::getWindowTitle() const
{
    return "Stackr - " + getDisplayName() + (dirty ? " *" : "");
}

juce::File SessionController::defaultLocation()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
}

SessionController::UiState SessionController::captureUi() const
{
    return host.captureUi ? host.captureUi() : UiState {};
}

//==============================================================================
// "Unsaved changes" = the signature differs from the one captured at the last save/load/new.
// It covers recorded content (per-engine revision), transient record/overdub states, mixer
// settings, master length and the group config. Cheap enough to poll a few times a second.
juce::String SessionController::computeSignature() const
{
    const auto ui = captureUi();
    juce::String s;
    s << (juce::int64) ui.masterLoopLength << '|' << ui.masterTrack << '|'
      << juce::JSON::toString (ui.groups, true).hashCode64() << '|'
      << juce::JSON::toString (ui.tempo, true).hashCode64() << '|'
      << juce::JSON::toString (ui.drums, true).hashCode64() << '|';

    for (int i = 0; i < NUM_TRACKS; ++i)
    {
        auto& le = const_cast<AudioEngine&> (engine).getLoopEngine (i);
        auto& ts = const_cast<AudioEngine&> (engine).getTrackState (i);
        const auto st = le.getState();
        const bool transient = st == LoopState::Recording || st == LoopState::Overdubbing;
        s << (int) le.getContentRevision() << ',' << (transient ? 1 : 0) << ','
          << juce::roundToInt (ts.volume.load (std::memory_order_relaxed) * 1000.0f) << ','
          << (int) ts.muted.load (std::memory_order_relaxed) << (int) ts.soloed.load (std::memory_order_relaxed) << ';';
    }
    return s;   // the active tone is deliberately not part of 'unsaved changes' (pedal tone changes are performance, not edits)
}

void SessionController::refreshDirty()
{
    const auto sig = computeSignature();
    const bool nowDirty = sig != savedSignature;
    const bool changed = nowDirty != dirty || sig != lastSignature;
    dirty = nowDirty;
    lastSignature = sig;
    if (changed && host.stateChanged)
        host.stateChanged();
}

void SessionController::tick()
{
    if (! busy)
        refreshDirty();
}

bool SessionController::anyLoopActive() const
{
    for (int i = 0; i < NUM_TRACKS; ++i)
    {
        const auto st = const_cast<AudioEngine&> (engine).getLoopEngine (i).getState();
        if (st == LoopState::Playing || st == LoopState::Overdubbing || st == LoopState::Recording)
            return true;
    }
    return false;
}

//==============================================================================
// Async confirmation. Result convention of AlertWindow::showAsync with 3 buttons: 1, 2, 0 (cancel).
void SessionController::confirmDiscardThen (const juce::String& what, bool warnIfPlaying, std::function<void()> proceed)
{
    refreshDirty();
    juce::WeakReference<SessionController> self (this);

    if (dirty)
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions::makeOptionsYesNoCancel (
                juce::MessageBoxIconType::QuestionIcon, "Unsaved changes",
                "Save changes to \"" + getDisplayName() + "\" before " + what + "?",
                "Save", "Don't Save", "Cancel"),
            [self, proceed] (int result)
            {
                if (self == nullptr) return;
                if (result == 1)
                    self->saveThen ([self, proceed] (bool ok) { if (ok && self != nullptr) proceed(); });
                else if (result == 2)
                    proceed();
                // 0 = cancel
            });
        return;
    }

    if (warnIfPlaying && anyLoopActive())
    {
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions::makeOptionsOkCancel (
                juce::MessageBoxIconType::WarningIcon, "Loops are running",
                "The loops that are currently playing will be replaced.", "Continue", "Cancel"),
            [self, proceed] (int result) { if (self != nullptr && result == 1) proceed(); });
        return;
    }

    proceed();
}

//==============================================================================
void SessionController::newSession()
{
    if (busy) { say ("Busy - try again in a moment"); return; }
    juce::WeakReference<SessionController> self (this);
    confirmDiscardThen ("starting a new session", true, [self] { if (self != nullptr) self->doNew(); });
}

void SessionController::doNew()
{
    if (host.clearAll) host.clearAll();
    if (host.resetMixer) host.resetMixer();
    currentFile = juce::File();
    loadedToneId = {};
    savedSignature = computeSignature();
    refreshDirty();
    say ("New session");
}

//==============================================================================
void SessionController::chooseSaveFile (std::function<void (juce::File)> chosen)
{
    const auto start = (currentFile != juce::File() ? currentFile : defaultLocation().getChildFile ("Untitled.stackr"));
    chooser = std::make_unique<juce::FileChooser> ("Save session as", start, "*.stackr");
    juce::WeakReference<SessionController> self (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [self, chosen] (const juce::FileChooser& fc)
                          {
                              if (self == nullptr) return;
                              const auto typed = fc.getResult();
                              if (typed == juce::File())
                                  return;
                              const auto f = session::withBundleExtension (typed);
                              if (f != typed && f.exists())
                              {
                                  // The native panel only checked the name as typed; ".stackr" was appended afterwards.
                                  juce::AlertWindow::showAsync (
                                      juce::MessageBoxOptions::makeOptionsOkCancel (
                                          juce::MessageBoxIconType::WarningIcon, "Replace existing session?",
                                          "\"" + f.getFileName() + "\" already exists. Replace it?", "Replace", "Cancel"),
                                      [self, f, chosen] (int result) { if (self != nullptr && result == 1) chosen (f); });
                                  return;
                              }
                              chosen (f);
                          });
}

void SessionController::saveThen (std::function<void (bool)> done)
{
    if (currentFile == juce::File())
    {
        juce::WeakReference<SessionController> self (this);
        chooseSaveFile ([self, done] (juce::File f) { if (self != nullptr) self->saveTo (f, done); });
        // cancelled chooser => `done` is never called => the pending action is dropped (== Cancel)
    }
    else
        saveTo (currentFile, std::move (done));
}

void SessionController::save()   { if (busy) { say ("Busy - try again in a moment"); return; } saveThen ([] (bool) {}); }

void SessionController::saveAs()
{
    if (busy) { say ("Busy - try again in a moment"); return; }
    juce::WeakReference<SessionController> self (this);
    chooseSaveFile ([self] (juce::File f) { if (self != nullptr) self->saveTo (f, [] (bool) {}); });
}

void SessionController::saveTo (const juce::File& dest, std::function<void (bool)> done)
{
    if (busy) { say ("Busy - try again in a moment"); done (false); return; }

    const double rate = engine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
    if (rate <= 0.0) { say ("No audio device - cannot save"); done (false); return; }

    // 1. Snapshot (message thread, audio keeps running).
    if (host.prepareForSave)
        host.prepareForSave();   // APP-M3: the drum plug-in's state is captured here, not by the 4 Hz dirty check
    auto model = std::make_shared<session::SessionModel>();
    auto audio = std::make_shared<session::AudioSet>();
    const auto ui = captureUi();

    model->sampleRate = rate;
    model->masterLoopLength = ui.masterLoopLength;
    model->masterTrack = ui.masterTrack;
    model->groups = ui.groups;
    model->tempo = ui.tempo;
    model->drums = ui.drums;
    model->appVersion = JUCE_APPLICATION_VERSION_STRING;
    model->savedAt = juce::Time::getCurrentTime().toISO8601 (true);
    model->toneId = (host.getToneId && host.getToneId().isNotEmpty()) ? host.getToneId() : loadedToneId;

    for (int i = 0; i < NUM_TRACKS; ++i)
    {
        LoopEngine::SaveSnapshot snap;
        if (! engine.getLoopEngine (i).captureForSave (snap))
        {
            say ("Finish recording before saving");
            done (false);
            return;
        }
        auto& tm = model->tracks[(size_t) i];
        auto& ts = engine.getTrackState (i);
        tm.length = (juce::int64) snap.loop.size();
        tm.multiplier = (ui.masterLoopLength > 0 && tm.length > 0 && tm.length % ui.masterLoopLength == 0)
                            ? juce::jlimit (1, session::MAX_MULTIPLIER, (int) (tm.length / ui.masterLoopLength)) : 1;
        tm.volume = ts.volume.load (std::memory_order_relaxed);
        tm.muted  = ts.muted.load (std::memory_order_relaxed);
        tm.soloed = ts.soloed.load (std::memory_order_relaxed);
        tm.phaseOrigin = snap.phaseOrigin;
        (*audio)[(size_t) i].loop = std::move (snap.loop);
        (*audio)[(size_t) i].undo = std::move (snap.undo);
    }
    {
        bool any = false;
        for (auto& a : *audio) any = any || ! a.loop.empty();
        if (! any) model->masterLoopLength = 0;   // nothing recorded -> no master loop
    }
    model->masterTrack = session::pickMasterTrack (*model);   // APP-M4: master track cleared -> a track that still holds the bar
    const auto sigAtSnapshot = computeSignature();

    // 2. Write on the worker.
    busy = true;
    say ("Saving...");
    juce::WeakReference<SessionController> self (this);
    pool.addJob ([self, dest, model, audio, sigAtSnapshot, done]
    {
        juce::Result result = juce::Result::ok();
        try { result = session::saveBundle (dest, *model, *audio); }
        catch (const std::exception& e) { result = juce::Result::fail (juce::String ("Unexpected error while saving: ") + e.what()); }
        catch (...) { result = juce::Result::fail ("Unexpected error while saving."); }
        juce::MessageManager::callAsync ([self, dest, result, sigAtSnapshot, done]
        {
            if (self == nullptr) return;
            self->finishOperation();
            if (result.wasOk())
            {
                self->currentFile = dest;
                self->savedSignature = sigAtSnapshot;   // edits made while writing stay "unsaved"
                self->remember (dest);
                self->refreshDirty();
                self->say ("Saved " + nameForFile (dest));
                done (true);
            }
            else
            {
                self->say ("Save failed");
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not save session",
                                                        result.getErrorMessage());
                done (false);
            }
        });
    });
}

//==============================================================================
void SessionController::openSession()
{
    if (busy) { say ("Busy - try again in a moment"); return; }
    juce::WeakReference<SessionController> self (this);
    confirmDiscardThen ("opening another session", true, [self]
    {
        if (self == nullptr) return;
        const auto sigAtConfirm = self->computeSignature();   // anything recorded after this asks again
        const auto start = self->currentFile != juce::File() ? self->currentFile.getParentDirectory() : defaultLocation();
        self->chooser = std::make_unique<juce::FileChooser> ("Open session (choose a .stackr folder)", start);
        self->chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                    [self, sigAtConfirm] (const juce::FileChooser& fc)
                                    {
                                        if (self == nullptr) return;
                                        const auto f = fc.getResult();
                                        if (f != juce::File())
                                            self->loadFrom (f, sigAtConfirm);
                                    });
    });
}

void SessionController::loadFrom (const juce::File& src, const juce::String& sigAtStart)
{
    if (busy) { say ("Busy - try again in a moment"); return; }

    const double rate = engine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
    const int64_t capacity = engine.getLoopEngine (0).getBufferCapacity();
    if (rate <= 0.0 || capacity <= 0)
    {
        say ("Start an audio device before opening a session");
        return;
    }

    busy = true;
    say ("Loading " + nameForFile (src) + "...");
    juce::WeakReference<SessionController> self (this);
    pool.addJob ([self, src, rate, capacity, sigAtStart]
    {
        auto result = std::make_shared<session::LoadResult>();
        try { *result = session::loadBundle (src, rate, capacity); }
        catch (const std::exception& e) { result->ok = false; result->error = juce::String ("Unexpected error while reading the session: ") + e.what(); }
        catch (...) { result->ok = false; result->error = "Unexpected error while reading the session."; }
        juce::MessageManager::callAsync ([self, src, rate, result, sigAtStart]
        {
            if (self == nullptr) return;
            self->finishLoad (std::move (*result), src, rate, sigAtStart);
        });
    });
}

void SessionController::finishOperation()
{
    busy = false;
    if (pendingQuit)
    {
        auto q = std::move (pendingQuit);
        pendingQuit = nullptr;
        requestQuit (std::move (q));
    }
}

void SessionController::finishLoad (session::LoadResult r, const juce::File& src, double targetRate,
                                    const juce::String& sigAtStart)
{
    if (! r.ok)
    {
        finishOperation();
        say ("Open failed");
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not open session", r.error);
        return;
    }

    const double rateNow = engine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
    if (std::abs (rateNow - targetRate) >= 0.5)
    {
        finishOperation();
        say ("Audio device changed while loading - open the session again");
        return;
    }

    // Loading replaces every track. If anything changed since the user confirmed (recorded during the
    // dialog or the background read), ask again instead of silently wiping it.
    if (computeSignature() != sigAtStart)
    {
        auto held = std::make_shared<session::LoadResult> (std::move (r));
        juce::WeakReference<SessionController> self (this);
        juce::AlertWindow::showAsync (
            juce::MessageBoxOptions::makeOptionsOkCancel (
                juce::MessageBoxIconType::WarningIcon, "Replace new changes?",
                "You changed the loops while the session was loading. Opening it will discard those changes.",
                "Open Anyway", "Cancel"),
            [self, held, src] (int result)
            {
                if (self == nullptr) return;
                if (result == 1) self->applyLoad (std::move (*held), src);
                else { self->finishOperation(); self->say ("Open cancelled"); }
            });
        return;
    }

    applyLoad (std::move (r), src);
}

void SessionController::applyLoad (session::LoadResult r, const juce::File& src)
{
    finishOperation();

    // Replace whatever is running. Engines are Empty after clearAll, which installLoop requires.
    if (host.clearAll) host.clearAll();

    std::array<bool, NUM_TRACKS> installed {};
    for (int i = 0; i < NUM_TRACKS; ++i)
    {
        auto& tm = r.model.tracks[(size_t) i];
        auto& a = r.audio[(size_t) i];
        if (a.loop.empty()) continue;
        installed[(size_t) i] = engine.getLoopEngine (i).installLoop (
            a.loop.data(), (int64_t) a.loop.size(), a.undo.empty() ? nullptr : a.undo.data(), tm.phaseOrigin);
        if (! installed[(size_t) i])
        {
            tm.length = 0;
            r.notices.add ("Track " + juce::String (i + 1) + " could not be loaded.");
        }
    }

    // Master must reference a track that actually loaded.
    bool any = false;
    for (bool b : installed) any = any || b;
    if (! any) r.model.masterLoopLength = 0;
    else if (! installed[(size_t) r.model.masterTrack])
        for (int i = 0; i < NUM_TRACKS; ++i)
            if (installed[(size_t) i]) { r.model.masterTrack = i; break; }

    if (host.applyLoaded) host.applyLoaded (r.model, installed);
    loadedToneId = r.model.toneId;
    if (host.applyToneId && r.model.toneId.isNotEmpty() && ! host.applyToneId (r.model.toneId))
        r.notices.add ("The tone saved with this session (" + r.model.toneId + ") no longer exists; the current tone was kept.");

    currentFile = src;
    remember (src);
    savedSignature = computeSignature();
    refreshDirty();

    juce::StringArray problems;
    for (const auto& n : r.notices)
        if (! n.startsWith ("Resampled"))
            problems.add (n);

    if (problems.isEmpty())
        say (r.resampled ? "Opened " + nameForFile (src) + " (resampled)" : "Opened " + nameForFile (src));
    else
    {
        say ("Opened with problems");
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                "Session opened with problems",
                                                problems.joinIntoString ("\n"));
    }
}

//==============================================================================
void SessionController::requestQuit (std::function<void()> quitNow)
{
    if (busy)
    {
        pendingQuit = std::move (quitNow);   // runs (after the dirty check) when the save/load finishes
        say ("Finishing the current save/load, then quitting...");
        return;
    }
    confirmDiscardThen ("quitting", false, std::move (quitNow));
}

//==============================================================================
void SessionController::remember (const juce::File& f)
{
    if (auto* settings = engine.getUserSettings())
    {
        settings->setValue (kLastSessionKey, f.getFullPathName());
        settings->saveIfNeeded();
    }
}

void SessionController::offerReopenLast()
{
    auto* settings = engine.getUserSettings();
    if (settings == nullptr || ! settings->containsKey (kLastSessionKey))
        return;
    const juce::File f (settings->getValue (kLastSessionKey));
    session::recoverInterruptedSave (f);
    if (! session::looksLikeBundle (f))
        return;

    refreshDirty();
    if (dirty || busy)
        return;    // never offer to replace work that already exists
    const auto sigAtOffer = computeSignature();
    juce::WeakReference<SessionController> self (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions::makeOptionsOkCancel (
            juce::MessageBoxIconType::QuestionIcon, "Reopen last session?",
            "Open \"" + nameForFile (f) + "\"? Loops come up stopped.", "Open", "Not now"),
        [self, f, sigAtOffer] (int result)
        {
            if (self == nullptr || result != 1) return;
            // Anything recorded while the prompt was open: loadFrom/finishLoad re-checks and asks.
            self->loadFrom (f, sigAtOffer);
        });
}
