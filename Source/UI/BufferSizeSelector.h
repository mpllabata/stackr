#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

//==============================================================================
/**
    BufferSizeSelector - ComboBox for selecting audio buffer size.

    Queries the current AudioIODevice for its available buffer sizes, intersects
    with the preferred set {32, 64, 128, 256, 512}, and shows the result in a
    labelled dropdown. Updates the AudioDeviceManager on selection change.

    Auto-refreshes on device change via ChangeListener.
*/
class BufferSizeSelector final : public juce::Component,
                                 public juce::ChangeListener
{
public:
    /** APP-H2: setAudioDeviceSetup error for the user. */
    std::function<void (const juce::String&)> onError;

    //==========================================================================
    BufferSizeSelector();
    ~BufferSizeSelector() override;

    //==========================================================================
    /** Attach to an AudioDeviceManager. Call once before adding to component tree. */
    void setDeviceManager (juce::AudioDeviceManager* dm);

    /** Repopulate the ComboBox from the current device's available buffer sizes. */
    void refreshBufferSizes();

    //==========================================================================
    // juce::Component
    void resized() override;
    void paint (juce::Graphics& g) override;

    //==========================================================================
    // juce::ChangeListener
    void changeListenerCallback (juce::ChangeBroadcaster* source) override;

private:
    //==========================================================================
    juce::AudioDeviceManager* deviceManager { nullptr };

    juce::Label    label;
    juce::ComboBox combo;

    /** Guard against re-entrant callbacks while refreshing. */
    bool refreshing { false };

    /** Preferred buffer sizes shown when device supports them. */
    static const int preferredSizes[];
    static const int numPreferred;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BufferSizeSelector)
};
