#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include "../Audio/AudioEngine.h"
#include "../Audio/ToneChainPlugins.h"
#include "../Tone/ToneLibrary.h"
#include "../Tone/ToneList.h"
#include "../Tone/ToneSwitcher.h"
#include "Theme.h"

#include <memory>
#include <vector>

//==============================================================================
/**
    ToneStrip -- slim row hosting ONE guitar plugin (any scanned AU/VST3 effect; Guitar Rig 7 is a quick pick)
    in the InputPluginChain.

    [ Choose plugin... | <name> ] [Open] [Bypass] [x] <status message>

    Message thread only. Plugins are probed in a child process (crash-safe, see PluginScan.h), keeps the
    plugin editor in a separate window, drives AudioEngine::setToneChainEnabled
    and persists the chain state in the app settings:
      "toneChainState"    base64 of InputPluginChain::saveState()
      "toneChainBypassed" bool
      "toneChainPluginId" PluginDescription::createIdentifierString() of the plugin (settings from before the
                          picker have only the state blob: the id is derived from it on first start)
      "toneChainLoading"  crash-guard marker, present only while the plugin loads/restores (PLG-H2)
      "toneListState"     ToneList::serialise() (active tone list + position)
      "toneQuantize", "toneWrap" bool
    Tones (M5): snapshots of the whole chain, one file each in ~/Library/Application Support/Stackr/Tones;
    switching goes through ToneSwitcher -> InputPluginChain::switchToPreset. See the M5 spec.
    See CODEMAP.md (ToneStrip) and .planning/TONE-CHAIN-ARCHITECTURE.md section 7.
*/
class ToneStrip final : public juce::Component,
                         private juce::Timer
{
public:
    explicit ToneStrip (AudioEngine& engine);
    ~ToneStrip() override;

    /** Closes the editor window and saves chain state. Call before the AudioEngine shuts down. */
    void shutdown();

    void resized() override;
    void paint (juce::Graphics& g) override;

    /** Pedal / UI tone navigation (act on the active tone list). */
    void nextTone()  { switcher->next();  afterToneRequest(); }
    void prevTone()  { switcher->prev();  afterToneRequest(); }
    void firstTone() { switcher->first(); afterToneRequest(); }

    /** Sessions (M6): id of the requested/active tone ("" when none), and a switch to a library tone by id
        (adds it to the active list if needed). Returns false if no such tone exists in the library. */
    juce::String getActiveToneId() const { return toneList.getCurrentId(); }
    bool switchToToneId (const juce::String& id);

    //==========================================================================
    // Songs / Tones page API (M7)
    const std::vector<Tone>& getTones() const noexcept { return tones; }
    const ToneList& getToneList() const noexcept { return toneList; }
    /** "Tone 2/4: Crunch" (or the no-tones hint) for the stage status line. */
    const juce::String& getToneText() const noexcept { return toneText; }
    /** Replaces the active tone list with `ids` (unknown ids dropped). applyFirst: switch to its first tone;
        otherwise the current tone stays current if it is still in the list and nothing is loaded. */
    void setActiveToneList (const std::vector<juce::String>& ids, bool applyFirst);
    bool renameTone (const juce::String& id, const juce::String& newName);
    bool deleteTone (const juce::String& id);
    /** Adds/removes a library tone to/from the active list (keeps the sound unless the current one goes). */
    void toggleInActiveList (const juce::String& id);
    /** Fired (message thread) when the library or the active list changed through the API above or a save. */
    std::function<void()> onLibraryChanged;

    /** Tone guides page (M19): show the Guitar Rig editor window (false if no plugin is loaded), and run the normal
        Save tone prompt with `suggestedName` pre-filled (no-op when no plugin is loaded / a switch is in flight). */
    bool showPluginEditor();
    bool isPluginLoaded() const { return hasPlugin(); }
    void promptSaveToneAs (const juce::String& suggestedName) { promptSaveTone (suggestedName); }

    /** Extra latency (ms) the chain adds, for the latency readout. 0 when no plugin or bypassed. */
    double getChainLatencyMs() const;

    static constexpr int preferredHeight = 34;

private:
    class EditorWindow;
    class ChainBackend;

    void timerCallback() override;
    void afterToneRequest();
    void reloadToneLibrary();
    void promptSaveTone (const juce::String& suggestedName = {});
    void saveTone (const juce::String& name);
    void showTonesMenu();
    void notifyLibraryChanged() { if (onLibraryChanged) onLibraryChanged(); }
    void refreshToneText();
    void applyToneBypass (const Tone& tone);
    bool switchInFlight() const;
    void saveToneSettings();
    void restoreToneSettings();
    const Tone* findTone (const juce::String& id) const;

    void showPicker();
    void chooseEffect (const juce::PluginDescription& description);
    void scanThen (std::function<void()> next, bool retryBlocked = false);
    void persistKnownPlugins();
    void loadGuitarRig();
    void probeCandidate (std::shared_ptr<std::vector<juce::File>> candidates, size_t index,
                        const juce::String& lastError);
    void loadProbed (const juce::PluginDescription& probed);
    void retryScan();
    void removePlugin();
    void openEditor();
    void closeEditor();
    void setBypassed (bool shouldBypass);
    void restoreFromSettings();
    void holdSavedChain (const juce::String& pluginName, const juce::String& why);
    void saveToSettings();
    /** Debounced (2 s idle) saveToSettings(); the tone-apply path uses this so it never blocks the message thread. */
    void scheduleSave();
    struct SaveTimer final : juce::Timer
    {
        ToneStrip* owner = nullptr;
        void timerCallback() override { stopTimer(); if (owner != nullptr) owner->saveToSettings(); }
    } saveTimer;
    void refresh();
    void showMessage (const juce::String& text, bool isError);

    bool hasPlugin() const;
    juce::AudioProcessor* getPlugin() const;

    AudioEngine& audioEngine;

    juce::TextButton loadButton { "Choose plugin..." };
    juce::TextButton openButton { "Open" };
    juce::TextButton removeButton { juce::String::fromUTF8 ("\xC3\x97") };
    juce::TextButton retryButton { "Retry" };   // shown only when the plugin was blacklisted
    juce::ToggleButton bypassButton { "Bypass" };
    juce::TextButton saveToneButton { "Save tone" };
    juce::TextButton tonesButton { "Tones" };
    juce::Label messageLabel;

    tonechain::LoadGuard guard { nullptr };
    ToneLibrary toneLibrary { ToneLibrary::defaultFolder() };
    std::vector<Tone> tones;
    ToneList toneList;
    std::unique_ptr<ChainBackend> backend;
    std::unique_ptr<ToneSwitcher> switcher;
    juce::String toneText;
    bool hasStatus = false; // a transient message (error/progress) is showing instead of the tone text

    std::unique_ptr<EditorWindow> editorWindow;
    bool loading = false;
    bool bypassed = false;
    bool scanning = false;
    // PLG-M4/H2: the saved chain could not be loaded (plugin missing, blocked, or the last launch died loading it).
    // It stays in the settings, untouched, until the user removes it or loads something else.
    bool heldSaved = false;
    juce::String heldName;
    juce::String lastPickedFile;   // fileOrIdentifier of the last picked plugin (for Retry after a scanner block)

    JUCE_DECLARE_WEAK_REFERENCEABLE (ToneStrip)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ToneStrip)
};
