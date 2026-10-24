#include "AudioPage.h"
#include "Theme.h"

namespace th = miggy::theme;

AudioPage::AudioPage (DeviceSelector& d, BufferSizeSelector& b, juce::TextButton& m)
    : deviceSelector (d), bufferSelector (b), measureButton (m)
{
    title.setText ("Audio", juce::dontSendNotification);
    title.setFont (th::displayFont (20.0f, true));
    title.setColour (juce::Label::textColourId, th::fgPrimary);
    bufferLabel.setText ("Buffer size", juce::dontSendNotification);
    bufferLabel.setFont (th::labelFont (12.0f));
    bufferLabel.setColour (juce::Label::textColourId, th::fgSecondary);
    hint.setText ("Input gain and monitor volume stay on the Play screen. MEASURE needs a loopback cable "
                  "from the interface output to its input.", juce::dontSendNotification);
    hint.setFont (th::labelFont (12.0f));
    hint.setColour (juce::Label::textColourId, th::fgTertiary);
    hint.setJustificationType (juce::Justification::topLeft);

    addAndMakeVisible (title);
    addAndMakeVisible (bufferLabel);
    addAndMakeVisible (hint);
    addAndMakeVisible (deviceSelector);
    addAndMakeVisible (bufferSelector);
    addAndMakeVisible (measureButton);
}

void AudioPage::paint (juce::Graphics&) {}

void AudioPage::resized()
{
    auto r = getLocalBounds().reduced (20, 16);
    title.setBounds (r.removeFromTop (30));
    r.removeFromTop (12);
    deviceSelector.setBounds (r.removeFromTop (44).withWidth (juce::jmin (r.getWidth(), 720)));
    r.removeFromTop (16);
    bufferLabel.setBounds (r.removeFromTop (18).withWidth (120));
    auto row = r.removeFromTop (44);
    bufferSelector.setBounds (row.removeFromLeft (96));
    row.removeFromLeft (16);
    measureButton.setBounds (row.removeFromLeft (84).withSizeKeepingCentre (84, 26));
    r.removeFromTop (16);
    hint.setBounds (r.removeFromTop (40).withWidth (juce::jmin (r.getWidth(), 720)));
}
