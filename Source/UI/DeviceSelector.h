#pragma once
#include <functional>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

//==============================================================================
/**
    DeviceSelector - Custom input/output device dropdown pair.

    Shows two ComboBoxes side by side: one for input device, one for output
    device. Each is labelled above. Registers as a ChangeListener on the
    AudioDeviceManager so it auto-refreshes when devices are added/removed.

    Does NOT use AudioDeviceSelectorComponent (per project decision: that
    component bundles all settings into one panel; we need separate, always-
    visible dropdowns in the main UI).
*/
class DeviceSelector final : public juce::Component,
                             public juce::ChangeListener
{
public:
    //==========================================================================
    DeviceSelector();
    ~DeviceSelector() override;

    //==========================================================================
    /** Attach to an AudioDeviceManager. Call once before adding to component tree. */
    void setDeviceManager (juce::AudioDeviceManager* dm);

    /** Repopulate both ComboBoxes from the current device manager state. */
    void refreshDeviceLists();

    //==========================================================================
    // juce::Component
    void resized() override;
    void paint (juce::Graphics& g) override;

    //==========================================================================
    // juce::ChangeListener -- auto-refresh when devices appear/disappear
    void changeListenerCallback (juce::ChangeBroadcaster* source) override;

    /** Set by MainComponent: true while any track holds a loop (device switches then ask first). */
    std::function<bool()> hasLoops;
    /** APP-H2: setAudioDeviceSetup's error string (a device that fails to open) for the user; never swallowed. */
    std::function<void (const juce::String&)> onError;

private:
    //==========================================================================
    void applyOrConfirm (bool isInput, const juce::String& deviceName);
    void applyDarkStyle (juce::ComboBox& box);

    //==========================================================================
    juce::AudioDeviceManager* deviceManager { nullptr };

    juce::Label inputLabel;
    juce::Label outputLabel;

    juce::ComboBox inputCombo;
    juce::ComboBox outputCombo;

    /** Guard against re-entrant selection callbacks while we're refreshing. */
    bool refreshing { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DeviceSelector)
};
