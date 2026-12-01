#pragma once
#include <functional>

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

//==============================================================================
/**
    ChannelSelector (APP-H2) - "Guitar input" channel and "Output" pair pickers for the current audio device, shown on the
    Audio page under the device dropdowns. Picks go through AudioDeviceManager::setAudioDeviceSetup (so they are
    persisted with the device state); see Audio/ChannelSelect.h for how the engine ends up reading the chosen channel.
*/
class ChannelSelector final : public juce::Component,
                              public juce::ChangeListener
{
public:
    ChannelSelector();
    ~ChannelSelector() override;

    void setDeviceManager (juce::AudioDeviceManager* dm);
    void refresh();

    void resized() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }

    /** A setAudioDeviceSetup error to show the user (never swallowed). */
    std::function<void (const juce::String&)> onError;

private:
    void applyChoice (bool isInput, int index);

    juce::AudioDeviceManager* deviceManager { nullptr };
    juce::Label inputLabel, outputLabel;
    juce::ComboBox inputCombo, outputCombo;
    bool refreshing { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChannelSelector)
};
