#include "ToneStrip.h"

namespace
{
    const char* const keyState    = "toneChainState";
    const char* const keyBypassed = "toneChainBypassed";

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
ToneStrip::ToneStrip (AudioEngine& engine) : audioEngine (engine)
{
    for (auto* b : { &loadButton, &openButton, &removeButton, &retryButton })
        addAndMakeVisible (*b);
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
    messageLabel.setText (text, juce::dontSendNotification);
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
    if (retryButton.isVisible())
    {
        retryButton.setBounds (area.removeFromLeft (56));
        area.removeFromLeft (6);
    }
    area.removeFromLeft (4);
    messageLabel.setBounds (area);
}
