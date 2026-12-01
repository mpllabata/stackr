#pragma once

#include "BufferSizeSelector.h"
#include "DeviceSelector.h"
#include "ChannelSelector.h"

//==============================================================================
/** AudioPage -- hosts the device / buffer-size selectors and the latency measure button (owned by
    MainComponent, re-parented here so they leave the Play screen). Gain knobs stay on Play. */
class AudioPage final : public juce::Component
{
public:
    AudioPage (DeviceSelector& devices, ChannelSelector& channels, BufferSizeSelector& buffer, juce::TextButton& measure);

    /** APP-M6: show (non-empty) or hide (empty) the "microphone access is off" row with its System Settings button. */
    void setMicBlockedMessage (const juce::String& message);

    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    DeviceSelector& deviceSelector;
    ChannelSelector& channelSelector;
    juce::Label micLabel;
    juce::TextButton micButton { "Open System Settings" };
    BufferSizeSelector& bufferSelector;
    juce::TextButton& measureButton;
    juce::Label title, bufferLabel, hint;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioPage)
};
