#include "ToneStrip.h"

namespace
{
    const char* const keyState    = "toneChainState";
    const char* const keyBypassed = "toneChainBypassed";
    const char* const keyToneList = "toneListState";
    const char* const keyQuantize = "toneQuantize";
    const char* const keyWrap     = "toneWrap";

    const char* const gr7Component = "/Library/Audio/Plug-Ins/Components/Guitar Rig 7.component";
    const char* const gr7Vst3      = "/Library/Audio/Plug-Ins/VST3/Guitar Rig 7.vst3";

    /** Prefer an audio effect, then a music effect, never an instrument. */
    const juce::PluginDescription* pickEffect (const juce::OwnedArray<juce::PluginDescription>& types)
    {
        const juce::PluginDescription* musicEffect = nullptr;

        for (auto* d : types)
        {
            if (d->isInstrument)
                continue;

            if (d->category.containsIgnoreCase ("Effect") && ! d->category.containsIgnoreCase ("Music"))
                return d;

            if (musicEffect == nullptr)
                musicEffect = d;
        }

        return musicEffect;
    }
}

//==============================================================================
class ToneStrip::EditorWindow final : public juce::DocumentWindow
{
public:
    EditorWindow (juce::AudioProcessorEditor* editor, const juce::String& title, std::function<void()> onClose)
        : DocumentWindow (title, miggy::theme::bgApp, DocumentWindow::closeButton),
          closeCallback (std::move (onClose))
    {
        setUsingNativeTitleBar (true);
        setContentOwned (editor, true);
        setResizable (editor->isResizable(), false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    void closeButtonPressed() override
    {
        // Deferred: the callback deletes this window.
        if (closeCallback)
            closeCallback();
    }

private:
    std::function<void()> closeCallback;
};

//==============================================================================
/** Adapts InputPluginChain / AudioEngine to the ToneSwitcher's backend interface. */
class ToneStrip::ChainBackend final : public ToneSwitchBackend
{
public:
    ChainBackend (AudioEngine& e, juce::WeakReference<ToneStrip> o) : engine (e), owner (o) {}
    ~ChainBackend() override { *alive = false; }

    void applyTone (const Tone& tone, std::function<void (bool, double)> done) override
    {
        engine.getInputPluginChain().switchToPreset (tone.preset,
            [flag = alive, onDone = std::move (done)] (const InputPluginChain::SwitchResult& r)
            {
                if (*flag)   // the strip (and switcher) may have been destroyed mid-load
                    onDone (r.ok, r.silentMs);
            },
            // Runs while the chain is still muted, so the bypass flag changes without an audible step.
            [weak = owner, tone]
            {
                if (auto* strip = weak.get())
                    strip->applyToneBypass (tone);
            });
    }

    bool recordingActive() const override
    {
        for (int t = 0; t < AudioEngine::NUM_TRACKS; ++t)
        {
            const auto st = engine.getLoopEngine (t).getState();
            if (st == LoopState::Armed || st == LoopState::Recording)
                return true;
        }
        return false;
    }

    double msToMasterBoundary() const override
    {
        const auto samples = engine.getMasterSamplesToBoundary();
        const double sr = engine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
        return samples < 0 || sr <= 0.0 ? -1.0 : 1000.0 * (double) samples / sr;
    }

private:
    AudioEngine& engine;
    juce::WeakReference<ToneStrip> owner;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
};

//==============================================================================
ToneStrip::ToneStrip (AudioEngine& engine) : audioEngine (engine)
{
    backend = std::make_unique<ChainBackend> (audioEngine, this);
    audioEngine.getInputPluginChain().onBeforeTeardown = [this] { closeEditor(); }; // editor must not outlive its plugin
    switcher = std::make_unique<ToneSwitcher> (*backend, toneList,
                                               [this] (const juce::String& id) { return findTone (id); });
    switcher->onApplied = [this] (const Tone& tone, bool ok, double silentMs)
    {
        if (ok)
        {
            scheduleSave();   // never synchronously: the pedal's next tone press queues behind it
            juce::Logger::writeToLog ("Tone '" + tone.name + "' applied, silent " + juce::String (silentMs, 1) + " ms");
        }

        if (! ok && ! switcher->hasPending() && switcher->getAppliedId().isNotEmpty())
            toneList.goToId (switcher->getAppliedId()); // the old sound is still playing: say so

        showMessage (ok ? juce::String() : "Tone '" + tone.name + "' could not be applied", ! ok);
        messageLabel.setTooltip (ok ? "Last tone switch was silent for " + juce::String (silentMs, 0) + " ms" : juce::String());
        refresh();
    };

    for (auto* b : { &loadButton, &openButton, &removeButton, &retryButton, &saveToneButton, &tonesButton })
        addAndMakeVisible (*b);
    saveToneButton.onClick = [this] { promptSaveTone(); };
    tonesButton.onClick    = [this] { showTonesMenu(); };
    retryButton.setVisible (false);
    retryButton.onClick = [this] { retryScan(); };

    // Persist the scan blacklist next to the app settings (a plugin that crashed the probe stays blocked).
    audioEngine.getInputPluginChain().getBlacklist().setFile (
        juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
            .getChildFile ("Stackr").getChildFile ("PluginBlacklist.xml"));

    addAndMakeVisible (bypassButton);
    bypassButton.setColour (juce::ToggleButton::textColourId, miggy::theme::fgPrimary);
    bypassButton.setColour (juce::ToggleButton::tickColourId, miggy::theme::stateRec);
    bypassButton.setColour (juce::ToggleButton::tickDisabledColourId, miggy::theme::fgDisabled);

    messageLabel.setFont (miggy::theme::labelFont (12.0f));
    messageLabel.setColour (juce::Label::textColourId, miggy::theme::fgSecondary);
    messageLabel.setJustificationType (juce::Justification::centredLeft);
    messageLabel.setMinimumHorizontalScale (0.8f);
    addAndMakeVisible (messageLabel);

    loadButton.onClick   = [this] { loadGuitarRig(); };
    openButton.onClick   = [this] { openEditor(); };
    removeButton.onClick = [this] { removePlugin(); };
    bypassButton.onClick = [this] { setBypassed (bypassButton.getToggleState()); };

    removeButton.setTooltip ("Remove plugin");

    reloadToneLibrary();
    restoreToneSettings();
    refresh();
    restoreFromSettings();
}

ToneStrip::~ToneStrip()
{
    shutdown();
}

void ToneStrip::shutdown()
{
    masterReference.clear(); // pending async callbacks become no-ops
    stopTimer();
    saveTimer.stopTimer();
    audioEngine.getInputPluginChain().onBeforeTeardown = nullptr;
    backend.reset(); // late switch completions must not reach the switcher
    saveToneSettings();
    if (hasPlugin())
        saveToSettings();
    closeEditor();
}

//==============================================================================
bool ToneStrip::hasPlugin() const
{
    return ! audioEngine.getInputPluginChain().getChainOrder().empty();
}

juce::AudioProcessor* ToneStrip::getPlugin() const
{
    auto& chain = audioEngine.getInputPluginChain();
    auto order = chain.getChainOrder();
    return order.empty() ? nullptr : chain.getProcessorForNode (order.front());
}

double ToneStrip::getChainLatencyMs() const
{
    if (! audioEngine.isToneChainEnabled())
        return 0.0;

    const double sr = audioEngine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
    return sr > 0.0 ? 1000.0 * audioEngine.getInputPluginChain().getLatencySamples() / sr : 0.0;
}

//==============================================================================
void ToneStrip::showMessage (const juce::String& text, bool isError)
{
    hasStatus = text.isNotEmpty();
    messageLabel.setText (hasStatus ? text : toneText, juce::dontSendNotification);
    messageLabel.setColour (juce::Label::textColourId,
                            isError ? miggy::theme::stateRec : miggy::theme::fgSecondary);
}

void ToneStrip::refresh()
{
    const bool loaded = hasPlugin();

    if (loading)
        loadButton.setButtonText ("Loading...");
    else if (loaded)
        loadButton.setButtonText (getPlugin() != nullptr ? getPlugin()->getName() : juce::String ("Guitar Rig 7"));
    else
        loadButton.setButtonText ("Load Guitar Rig 7");

    loadButton.setEnabled (! loading && ! loaded);
    openButton.setEnabled (loaded);
    removeButton.setEnabled (loaded && ! loading);
    bypassButton.setEnabled (loaded);
    bypassButton.setToggleState (bypassed, juce::dontSendNotification);
    saveToneButton.setEnabled (loaded && ! loading);
    refreshToneText();
}

//==============================================================================
// Tones (M5)
const Tone* ToneStrip::findTone (const juce::String& id) const
{
    for (const auto& t : tones)
        if (t.id == id)
            return &t;
    return nullptr;
}

void ToneStrip::applyToneBypass (const Tone& tone)
{
    bypassed = tone.bypassed;
    audioEngine.setToneChainEnabled (hasPlugin() && ! bypassed);
}

bool ToneStrip::switchInFlight() const
{
    return switcher != nullptr && (switcher->isBusy() || switcher->hasPending());
}

void ToneStrip::refreshToneText()
{
    if (toneList.size() == 0)
        toneText = "No tones - dial one in, then Save tone";
    else
    {
        const auto* t = findTone (toneList.getCurrentId());
        toneText = "Tone " + (toneList.getIndex() < 0 ? juce::String ("-") : juce::String (toneList.getIndex() + 1))
                 + "/" + juce::String (toneList.size()) + ": "
                 + (t != nullptr ? t->name : juce::String (toneList.getIndex() < 0 ? "-" : "?"))
                 + (switcher != nullptr && switcher->isDeferred() ? "  (queued - recording)"
                    : switcher != nullptr && (switcher->isBusy() || switcher->hasPending()) ? "  ..." : "");
    }

    if (! hasStatus)
        messageLabel.setText (toneText, juce::dontSendNotification);
}

void ToneStrip::afterToneRequest()
{
    refreshToneText();
    saveToneSettings();

    if (switcher->hasPending() || switcher->isBusy())
        startTimer (5);
    else
        stopTimer();
}

bool ToneStrip::switchToToneId (const juce::String& id)
{
    if (id.isEmpty() || findTone (id) == nullptr)
        return false;
    if (! toneList.contains (id))
        toneList.add (id);
    if (toneList.getCurrentId() == id)
        switcher->requestCurrent();
    else
        switcher->goTo (toneList.indexOf (id));
    afterToneRequest();
    return true;
}

void ToneStrip::scheduleSave()
{
    saveTimer.owner = this;
    saveTimer.startTimer (2000);   // debounce: restarts on every call
}

void ToneStrip::timerCallback()
{
    switcher->tick();

    if (! switcher->hasPending() && ! switcher->isBusy())
        stopTimer();

    refreshToneText();
}

void ToneStrip::reloadToneLibrary()
{
    juce::StringArray problems;
    tones = toneLibrary.loadAll (&problems);

    std::vector<juce::String> ids;
    for (const auto& t : tones)
        ids.push_back (t.id);
    toneList.prune (ids);

    if (! problems.isEmpty())
        showMessage (juce::String (problems.size()) + " tone file(s) skipped (unreadable): "
                         + problems.joinIntoString (", "), true);
}

void ToneStrip::promptSaveTone (const juce::String& suggestedName)
{
    if (! hasPlugin())
        return;

    if (switchInFlight())
    {
        showMessage ("Wait for the tone switch to finish before saving", true);
        return;
    }

    auto* window = new juce::AlertWindow ("Save tone", "Name this tone (captures the current sound of the plugin chain):",
                                          juce::MessageBoxIconType::NoIcon);
    window->addTextEditor ("name", suggestedName.isNotEmpty() ? suggestedName : "Tone " + juce::String ((int) tones.size() + 1));
    window->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    window->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::WeakReference<ToneStrip> weakSelf (this);
    window->enterModalState (true, juce::ModalCallbackFunction::create ([weakSelf, window] (int result)
    {
        auto name = window->getTextEditorContents ("name").trim();
        if (result == 1 && name.isNotEmpty())
            if (auto* self = weakSelf.get())
                self->saveTone (name);
    }), true);
}

void ToneStrip::saveTone (const juce::String& name)
{
    if (! hasPlugin())
        return;

    if (switchInFlight()) // the live sound is mid-change: a snapshot now would capture garbage
    {
        showMessage ("A tone switch is in progress - try Save again in a moment", true);
        return;
    }

    Tone tone;
    tone.name = name;
    tone.bypassed = bypassed;
    tone.preset = audioEngine.getInputPluginChain().savePreset (name);

    if (! toneLibrary.save (tone))
    {
        showMessage ("Could not write the tone file in " + toneLibrary.getFolder().getFullPathName(), true);
        return;
    }

    tones.push_back (tone);
    toneList.add (tone.id);
    toneList.goToId (tone.id);
    switcher->setApplied (tone.id); // the live sound IS this tone
    showMessage ({}, false);
    afterToneRequest();
    notifyLibraryChanged();
}

void ToneStrip::setActiveToneList (const std::vector<juce::String>& idsIn, bool applyFirst)
{
    std::vector<juce::String> ids;
    for (const auto& id : idsIn)
        if (findTone (id) != nullptr && std::find (ids.begin(), ids.end(), id) == ids.end())
            ids.push_back (id);

    const auto keep = toneList.getCurrentId();
    const bool wrap = toneList.wrap;
    toneList.clear();
    for (const auto& id : ids)
        toneList.add (id);
    toneList.wrap = wrap;

    if (applyFirst)
    {
        if (toneList.size() > 0)
        {
            toneList.first();
            switcher->requestCurrent();
        }
        else
            switcher->setApplied ({});
    }
    else if (keep.isNotEmpty() && toneList.contains (keep))
        toneList.goToId (keep);   // sound unchanged: the list just gained/lost neighbours
    else
        toneList.clearCurrent();  // the live sound is not in this list: no current tone, Next lands on tone 1

    afterToneRequest();
    notifyLibraryChanged();
}

bool ToneStrip::renameTone (const juce::String& id, const juce::String& newName)
{
    const auto name = newName.trim();
    if (name.isEmpty())
        return false;
    for (auto& t : tones)
        if (t.id == id)
        {
            const auto old = t.name;
            t.name = name;
            t.preset.name = name;
            if (! toneLibrary.save (t))
            {
                t.name = old;
                t.preset.name = old;
                showMessage ("Could not write the tone file for \"" + old + "\"", true);
                return false;
            }
            refreshToneText();
            notifyLibraryChanged();
            return true;
        }
    return false;
}

bool ToneStrip::deleteTone (const juce::String& id)
{
    if (findTone (id) == nullptr)
        return false;

    const auto idBefore = toneList.getCurrentId();
    if (! toneLibrary.remove (id))
    {
        showMessage ("Could not delete the tone file", true);
        return false;
    }
    toneList.remove (id);
    tones.erase (std::remove_if (tones.begin(), tones.end(), [&id] (const Tone& x) { return x.id == id; }), tones.end());

    if (toneList.getCurrentId() != idBefore && toneList.size() > 0)
        switcher->requestCurrent();
    else if (toneList.size() == 0)
        switcher->setApplied ({});

    afterToneRequest();
    notifyLibraryChanged();
    return true;
}

void ToneStrip::toggleInActiveList (const juce::String& id)
{
    if (findTone (id) == nullptr)
        return;
    const auto idBefore = toneList.getCurrentId();
    if (toneList.contains (id))
        toneList.remove (id);
    else
        toneList.add (id);

    if (toneList.getCurrentId() != idBefore && toneList.size() > 0)
        switcher->requestCurrent();
    else if (toneList.size() == 0)
        switcher->setApplied ({});

    afterToneRequest();
    notifyLibraryChanged();
}

void ToneStrip::showTonesMenu()
{
    juce::PopupMenu menu;
    menu.addSectionHeader ("Active tone list (tick = in list)");

    for (size_t i = 0; i < tones.size(); ++i)
        menu.addItem (100 + (int) i, tones[i].name, true, toneList.contains (tones[i].id));

    if (tones.empty())
        menu.addItem (1, "(no saved tones)", false);

    const auto* current = findTone (toneList.getCurrentId());
    menu.addSeparator();
    menu.addItem (2, current != nullptr ? "Update \"" + current->name + "\" with the live sound" : juce::String ("Update current tone"),
                  current != nullptr && hasPlugin());
    menu.addItem (3, current != nullptr ? "Delete \"" + current->name + "\" from library" : juce::String ("Delete current tone"),
                  current != nullptr);
    menu.addSeparator();
    menu.addItem (4, "Switch on the loop boundary", true, switcher->quantizeToLoop);
    menu.addItem (5, "Wrap around at the ends", true, toneList.wrap);

    juce::WeakReference<ToneStrip> weakSelf (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (tonesButton), [weakSelf] (int r)
    {
        auto* self = weakSelf.get();
        if (self == nullptr || r == 0)
            return;

        const auto idBefore = self->toneList.getCurrentId();

        if ((r == 2) && self->switchInFlight())
        {
            self->showMessage ("Wait for the tone switch to finish before updating", true);
            return;
        }

        if (r >= 100)
        {
            if (static_cast<size_t> (r - 100) < self->tones.size())
            {
                const auto& id = self->tones[(size_t) (r - 100)].id;
                if (self->toneList.contains (id))
                    self->toneList.remove (id);
                else
                    self->toneList.add (id);
            }
        }
        else if (r == 2 || r == 3)
        {
            auto id = self->toneList.getCurrentId();
            for (auto& t : self->tones)
            {
                if (t.id != id)
                    continue;

                if (r == 2)
                {
                    t.preset = self->audioEngine.getInputPluginChain().savePreset (t.name);
                    t.bypassed = self->bypassed;
                    if (self->toneLibrary.save (t))
                        self->switcher->setApplied (t.id);
                    else
                        self->showMessage ("Could not write the tone file for \"" + t.name + "\"", true);
                }
                else
                {
                    if (! self->toneLibrary.remove (id))
                    {
                        self->showMessage ("Could not delete the tone file for \"" + t.name + "\"", true);
                        break;
                    }
                    self->toneList.remove (id);
                    self->tones.erase (std::remove_if (self->tones.begin(), self->tones.end(),
                                                       [&id] (const Tone& x) { return x.id == id; }),
                                       self->tones.end());
                }
                break;
            }
        }
        else if (r == 4)
            self->switcher->quantizeToLoop = ! self->switcher->quantizeToLoop;
        else if (r == 5)
            self->toneList.wrap = ! self->toneList.wrap;

        // The list's current tone changed without a pedal press (toggle/delete): make the sound follow so
        // the label never shows a tone that isn't playing.
        if (self->toneList.getCurrentId() != idBefore && self->toneList.size() > 0)
            self->switcher->requestCurrent();
        else if (self->toneList.size() == 0)
            self->switcher->setApplied ({});

        self->afterToneRequest();
        self->notifyLibraryChanged();
    });
}

void ToneStrip::saveToneSettings()
{
    auto* settings = audioEngine.getUserSettings();
    if (settings == nullptr)
        return;

    settings->setValue (keyToneList, toneList.serialise());
    settings->setValue (keyQuantize, switcher->quantizeToLoop);
    settings->setValue (keyWrap, toneList.wrap);
    settings->saveIfNeeded();
}

void ToneStrip::restoreToneSettings()
{
    auto* settings = audioEngine.getUserSettings();
    if (settings == nullptr)
        return;

    const bool wrap = settings->getBoolValue (keyWrap, false);
    toneList = ToneList::deserialise (settings->getValue (keyToneList));
    toneList.wrap = wrap;

    std::vector<juce::String> ids;
    for (const auto& t : tones)
        ids.push_back (t.id);
    toneList.prune (ids);

    switcher->quantizeToLoop = settings->getBoolValue (keyQuantize, false);
    switcher->setApplied (toneList.getCurrentId()); // the restored chain state is the last live sound
}

//==============================================================================
void ToneStrip::loadGuitarRig()
{
    if (loading || hasPlugin())
        return;

    juce::File file (gr7Component);
    if (! file.exists())
        file = juce::File (gr7Vst3);

    if (! file.exists())
    {
        showMessage ("Guitar Rig 7 not found in /Library/Audio/Plug-Ins (Components or VST3)", true);
        return;
    }

    auto& chain = audioEngine.getInputPluginChain();
    auto& blacklist = chain.getBlacklist();

    // Candidates in preference order; blacklisted ones (crashed/hung the scanner) are skipped.
    std::vector<juce::File> candidates;
    for (auto* path : { gr7Component, gr7Vst3 })
        if (juce::File (path).exists() && ! blacklist.contains (juce::File (path).getFullPathName()))
            candidates.emplace_back (path);

    if (candidates.empty())
    {
        showMessage ("Guitar Rig 7 crashed the plugin scanner and is blocked - press Retry to try again", true);
        retryButton.setVisible (true);
        resized();
        return;
    }

    loading = true;
    showMessage ("Scanning Guitar Rig 7 (safe mode)...", false);
    refresh();
    probeCandidate (std::make_shared<std::vector<juce::File>> (std::move (candidates)), 0, {});
}

// Probes candidates[index] in a child process; falls through to the next on failure/no effect type.
void ToneStrip::probeCandidate (std::shared_ptr<std::vector<juce::File>> candidates, size_t index,
                                const juce::String& lastError)
{
    auto& chain = audioEngine.getInputPluginChain();

    if (index >= candidates->size())
    {
        loading = false;
        const bool blocked = chain.getBlacklist().contains ((*candidates)[0].getFullPathName());
        showMessage (blocked ? "Guitar Rig 7 crashed the plugin scanner and was blocked - press Retry to try again"
                  : lastError.isNotEmpty() ? "Could not scan Guitar Rig 7 (" + lastError + ") - press Load to try again"
                                           : "Guitar Rig 7 found, but no usable effect type could be read from it", true);
        retryButton.setVisible (blocked);
        resized();
        refresh();
        return;
    }

    juce::WeakReference<ToneStrip> weakSelf (this);
    chain.scanFileAsync ((*candidates)[index],
        [weakSelf, candidates, index] (std::shared_ptr<juce::OwnedArray<juce::PluginDescription>> types,
                                       const juce::String& error)
        {
            auto* self = weakSelf.get();
            if (self == nullptr)
                return;

            const auto* description = pickEffect (*types);
            if (description == nullptr)
            {
                self->probeCandidate (candidates, index + 1, error);
                return;
            }

            self->showMessage ("Loading " + description->name + " (" + description->pluginFormatName + ")...", false);
            self->loadProbed (*description);
        });
}

void ToneStrip::loadProbed (const juce::PluginDescription& probed)
{
    auto& chain = audioEngine.getInputPluginChain();
    juce::WeakReference<ToneStrip> weakSelf (this);
    chain.addPluginAsync (probed, [weakSelf] (InputPluginChain::NodeID id, const juce::String& error)
    {
        auto* self = weakSelf.get();
        if (self == nullptr)
            return;

        self->loading = false;

        if (id.uid == 0)
        {
            self->showMessage ("Could not load Guitar Rig 7: " + error, true);
        }
        else
        {
            self->bypassed = false;
            self->audioEngine.setToneChainEnabled (true);
            self->showMessage ({}, false);
            self->saveToSettings();
        }

        self->refresh();
    });
}

void ToneStrip::retryScan()
{
    auto& blacklist = audioEngine.getInputPluginChain().getBlacklist();
    blacklist.remove (juce::File (gr7Component).getFullPathName());
    blacklist.remove (juce::File (gr7Vst3).getFullPathName());
    retryButton.setVisible (false);
    resized();
    loadGuitarRig();
}

//==============================================================================
void ToneStrip::removePlugin()
{
    closeEditor(); // the editor must die before its processor

    auto& chain = audioEngine.getInputPluginChain();
    audioEngine.setToneChainEnabled (false);

    for (auto id : chain.getChainOrder())
        chain.removePlugin (id);

    bypassed = false;
    showMessage ({}, false);
    saveToSettings();
    refresh();
}

void ToneStrip::setBypassed (bool shouldBypass)
{
    bypassed = shouldBypass;
    audioEngine.setToneChainEnabled (hasPlugin() && ! bypassed);
    saveToSettings();
    refresh();
}

//==============================================================================
bool ToneStrip::showPluginEditor()
{
    if (! hasPlugin())
        return false;
    openEditor();
    return true;
}

void ToneStrip::openEditor()
{
    if (editorWindow != nullptr)
    {
        editorWindow->toFront (true);
        return;
    }

    auto* plugin = getPlugin();
    if (plugin == nullptr)
        return;

    if (! plugin->hasEditor())
    {
        showMessage ("This plugin has no editor window", true);
        return;
    }

    auto* editor = plugin->createEditorIfNeeded();
    if (editor == nullptr)
    {
        showMessage ("Could not open the plugin editor", true);
        return;
    }

    juce::WeakReference<ToneStrip> weakSelf (this);
    editorWindow = std::make_unique<EditorWindow> (editor, plugin->getName(), [weakSelf]
    {
        // Defer so the window isn't deleted from inside its own button handler.
        juce::MessageManager::callAsync ([weakSelf]
        {
            if (auto* self = weakSelf.get())
            {
                self->closeEditor();
                self->saveToSettings(); // user may have edited the sound
            }
        });
    });
}

void ToneStrip::closeEditor()
{
    editorWindow.reset();
}

//==============================================================================
void ToneStrip::saveToSettings()
{
    auto* settings = audioEngine.getUserSettings();
    if (settings == nullptr)
        return;

    if (hasPlugin())
    {
        const auto block = audioEngine.getInputPluginChain().saveState();
        settings->setValue (keyState, block.toBase64Encoding());
        settings->setValue (keyBypassed, bypassed);
    }
    else
    {
        settings->removeValue (keyState);
        settings->removeValue (keyBypassed);
    }

    settings->saveIfNeeded();
}

void ToneStrip::restoreFromSettings()
{
    auto* settings = audioEngine.getUserSettings();
    if (settings == nullptr)
        return;

    const auto encoded = settings->getValue (keyState);
    if (encoded.isEmpty())
        return;

    juce::MemoryBlock block;
    if (! block.fromBase64Encoding (encoded) || block.getSize() == 0)
        return;

    bypassed = settings->getBoolValue (keyBypassed, false);
    loading = true;
    showMessage ("Restoring tone chain...", false);
    refresh();

    juce::WeakReference<ToneStrip> weakSelf (this);
    audioEngine.getInputPluginChain().restoreStateAsync (block.getData(), block.getSize(),
        [weakSelf] (int loaded, int)
        {
            auto* self = weakSelf.get();
            if (self == nullptr)
                return;

            self->loading = false;
            self->audioEngine.setToneChainEnabled (loaded > 0 && ! self->bypassed);
            auto& bl = self->audioEngine.getInputPluginChain().getBlacklist();
            const bool blocked = loaded == 0 && (bl.contains (juce::File (gr7Component).getFullPathName())
                                                 || bl.contains (juce::File (gr7Vst3).getFullPathName()));
            self->showMessage (loaded > 0 ? juce::String()
                               : blocked ? juce::String ("Saved plugin is blocked (it crashed the scanner) - press Retry")
                                         : juce::String ("Saved plugin not found"),
                               loaded == 0);
            if (blocked)
            {
                self->retryButton.setVisible (true);
                self->resized();
            }
            if (loaded == 0)
                self->bypassed = false;
            self->refresh();
        });
}

//==============================================================================
void ToneStrip::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (miggy::theme::bgLane);
    g.fillRoundedRectangle (bounds, (float) miggy::theme::radius4);
    g.setColour (miggy::theme::lineHairline);
    g.drawRoundedRectangle (bounds, (float) miggy::theme::radius4, 1.0f);
}

void ToneStrip::resized()
{
    auto area = getLocalBounds().reduced (6, 4);

    loadButton.setBounds (area.removeFromLeft (170));
    area.removeFromLeft (6);
    openButton.setBounds (area.removeFromLeft (56));
    area.removeFromLeft (6);
    bypassButton.setBounds (area.removeFromLeft (78));
    area.removeFromLeft (6);
    removeButton.setBounds (area.removeFromLeft (28));
    area.removeFromLeft (6);
    saveToneButton.setBounds (area.removeFromLeft (74));
    area.removeFromLeft (6);
    tonesButton.setBounds (area.removeFromLeft (54));
    area.removeFromLeft (6);
    if (retryButton.isVisible())
    {
        retryButton.setBounds (area.removeFromLeft (56));
        area.removeFromLeft (6);
    }
    area.removeFromLeft (4);
    messageLabel.setBounds (area);
}
