#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include "../Audio/AudioEngine.h"
#include "../Tone/ToneLibrary.h"
#include "../Tone/ToneList.h"
#include "../Tone/ToneSwitcher.h"
#include "Theme.h"

#include <memory>
#include <vector>

//==============================================================================
/**
    ToneStrip -- slim row hosting Guitar Rig 7 in the InputPluginChain.

    [ Load Guitar Rig 7 | <name> ] [Open] [Bypass] [x] <status message>

    Message thread only. Probes GR7 by file in a child process (crash-safe, see PluginScan.h), keeps the
    plugin editor in a separate window, drives AudioEngine::setToneChainEnabled
    and persists the chain state in the app settings:
      "toneChainState"    base64 of InputPluginChain::saveState()
      "toneChainBypassed" bool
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

    /** Extra latency (ms) the chain adds, for the latency readout. 0 when no plugin or bypassed. */
    double getChainLatencyMs() const;

    static constexpr int preferredHeight = 34;

private:
    class EditorWindow;
    class ChainBackend;

    void timerCallback() override;
    void afterToneRequest();
    void reloadToneLibrary();
    void promptSaveTone();
    void saveTone (const juce::String& name);
    void showTonesMenu();
    void refreshToneText();
    void applyToneBypass (const Tone& tone);
    bool switchInFlight() const;
    void saveToneSettings();
    void restoreToneSettings();
    const Tone* findTone (const juce::String& id) const;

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
    void saveToSettings();
    void refresh();
    void showMessage (const juce::String& text, bool isError);

    bool hasPlugin() const;
    juce::AudioProcessor* getPlugin() const;

    AudioEngine& audioEngine;

    juce::TextButton loadButton { "Load Guitar Rig 7" };
    juce::TextButton openButton { "Open" };
    juce::TextButton removeButton { juce::String::fromUTF8 ("\xC3\x97") };
    juce::TextButton retryButton { "Retry" };   // shown only when the plugin was blacklisted
    juce::ToggleButton bypassButton { "Bypass" };
    juce::TextButton saveToneButton { "Save tone" };
    juce::TextButton tonesButton { "Tones" };
    juce::Label messageLabel;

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

    JUCE_DECLARE_WEAK_REFERENCEABLE (ToneStrip)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ToneStrip)
};
