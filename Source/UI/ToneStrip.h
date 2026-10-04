#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include "../Audio/AudioEngine.h"
#include "Theme.h"

#include <memory>

//==============================================================================
/**
    ToneStrip -- slim row hosting Guitar Rig 7 in the InputPluginChain.

    [ Load Guitar Rig 7 | <name> ] [Open] [Bypass] [x] <status message>

    Message thread only. Loads GR7 directly by file (no plugin scan), keeps the
    plugin editor in a separate window, drives AudioEngine::setToneChainEnabled
    and persists the chain state in the app settings:
      "toneChainState"    base64 of InputPluginChain::saveState()
      "toneChainBypassed" bool
    See CODEMAP.md (ToneStrip) and .planning/TONE-CHAIN-ARCHITECTURE.md section 7.
*/
class ToneStrip final : public juce::Component
{
public:
    explicit ToneStrip (AudioEngine& engine);
    ~ToneStrip() override;

    /** Closes the editor window and saves chain state. Call before the AudioEngine shuts down. */
    void shutdown();

    void resized() override;
    void paint (juce::Graphics& g) override;

    /** Extra latency (ms) the chain adds, for the latency readout. 0 when no plugin or bypassed. */
    double getChainLatencyMs() const;

    static constexpr int preferredHeight = 34;

private:
    class EditorWindow;

    void loadGuitarRig();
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
    juce::ToggleButton bypassButton { "Bypass" };
    juce::Label messageLabel;

    std::unique_ptr<EditorWindow> editorWindow;
    bool loading = false;
    bool bypassed = false;

    JUCE_DECLARE_WEAK_REFERENCEABLE (ToneStrip)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ToneStrip)
};
