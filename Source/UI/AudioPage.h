#pragma once

#include "BufferSizeSelector.h"
#include "DeviceSelector.h"

//==============================================================================
/** AudioPage -- hosts the device / buffer-size selectors and the latency measure button (owned by
    MainComponent, re-parented here so they leave the Play screen). Gain knobs stay on Play. */
class AudioPage final : public juce::Component
{
public:
    AudioPage (DeviceSelector& devices, BufferSizeSelector& buffer, juce::TextButton& measure);

    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    DeviceSelector& deviceSelector;
    BufferSizeSelector& bufferSelector;
    juce::TextButton& measureButton;
    juce::Label title, bufferLabel, hint;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioPage)
};
