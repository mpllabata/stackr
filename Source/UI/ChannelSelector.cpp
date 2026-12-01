#include "ChannelSelector.h"
#include "Theme.h"
#include "../Audio/ChannelSelect.h"

namespace th = miggy::theme;

namespace
{
    void styleCombo (juce::ComboBox& box)
    {
        box.setColour (juce::ComboBox::backgroundColourId, th::bgLane);
        box.setColour (juce::ComboBox::textColourId, th::fgSecondary);
        box.setColour (juce::ComboBox::outlineColourId, th::lineHairline);
        box.setColour (juce::ComboBox::arrowColourId, th::fgTertiary);
        box.setTextWhenNothingSelected ("-- custom --");
    }

    void styleLabel (juce::Label& l, const juce::String& text)
    {
        l.setText (text, juce::dontSendNotification);
        l.setColour (juce::Label::textColourId, th::fgTertiary);
        l.setFont (th::labelFont (10.0f));
    }
}

ChannelSelector::ChannelSelector()
{
    styleLabel (inputLabel, "Guitar input channel");
    styleLabel (outputLabel, "Output channels");
    styleCombo (inputCombo);
    styleCombo (outputCombo);
    inputCombo.onChange  = [this] { if (! refreshing) applyChoice (true,  inputCombo.getSelectedId() - 1); };
    outputCombo.onChange = [this] { if (! refreshing) applyChoice (false, outputCombo.getSelectedId() - 1); };
    for (auto* c : std::initializer_list<juce::Component*> { &inputLabel, &outputLabel, &inputCombo, &outputCombo })
        addAndMakeVisible (*c);
}

ChannelSelector::~ChannelSelector()
{
    if (deviceManager != nullptr)
        deviceManager->removeChangeListener (this);
}

void ChannelSelector::setDeviceManager (juce::AudioDeviceManager* dm)
{
    if (deviceManager != nullptr)
        deviceManager->removeChangeListener (this);
    deviceManager = dm;
    if (deviceManager != nullptr)
    {
        deviceManager->addChangeListener (this);
        refresh();
    }
}

void ChannelSelector::refresh()
{
    if (deviceManager == nullptr)
        return;

    const juce::ScopedValueSetter<bool> guard (refreshing, true);
    inputCombo.clear (juce::dontSendNotification);
    outputCombo.clear (juce::dontSendNotification);

    auto* device = deviceManager->getCurrentAudioDevice();
    const bool open = device != nullptr;
    inputCombo.setEnabled (open);
    outputCombo.setEnabled (open);
    if (! open)
        return;

    const auto setup = deviceManager->getAudioDeviceSetup();

    const auto inNames = device->getInputChannelNames();
    for (int i = 0; i < inNames.size(); ++i)
        inputCombo.addItem ("Input " + juce::String (i + 1) + (inNames[i].isNotEmpty() ? "  (" + inNames[i] + ")" : juce::String()), i + 1);
    if (inNames.size() > 0)
        inputCombo.setSelectedId (channelselect::chosenInput (setup) + 1, juce::dontSendNotification);
    inputCombo.setEnabled (inNames.size() > 1);

    const int numOut = device->getOutputChannelNames().size();
    for (int p = 0; p < channelselect::numOutputPairs (numOut); ++p)
        outputCombo.addItem (channelselect::pairLabel (p, numOut), p + 1);
    const int pair = channelselect::chosenOutputPair (setup, numOut);
    if (pair >= 0)
        outputCombo.setSelectedId (pair + 1, juce::dontSendNotification);
    outputCombo.setEnabled (numOut > 2);
}

void ChannelSelector::applyChoice (bool isInput, int index)
{
    if (deviceManager == nullptr || index < 0)
        return;
    auto* device = deviceManager->getCurrentAudioDevice();
    if (device == nullptr)
        return;

    const int numOut = device->getOutputChannelNames().size();
    const auto apply = [] (ChannelSelector& self, bool input, int idx, int outs)
    {
        auto setup = self.deviceManager->getAudioDeviceSetup();
        if (input) channelselect::applyInput (setup, idx);
        else       channelselect::applyOutputPair (setup, idx, outs);
        const auto err = self.deviceManager->setAudioDeviceSetup (setup, true);
        if (err.isNotEmpty() && self.onError != nullptr)
            self.onError ("Could not change the channel: " + err);
        self.refresh();
    };

    // No confirmation (APP-H1) needed: the setup is read back from the manager, so sampleRate/bufferSize/device names are
    // unchanged and only the channel mask differs. A same-rate restart keeps the loops (prepareAudio sameRate).
    apply (*this, isInput, index, numOut);
}

void ChannelSelector::resized()
{
    const int gap = 8, halfW = (getWidth() - gap) / 2, labelH = 18, comboH = 26;
    const int y = (getHeight() - labelH - comboH) / 2;
    inputLabel.setBounds (0, y, halfW, labelH);
    inputCombo.setBounds (0, y + labelH, halfW, comboH);
    outputLabel.setBounds (halfW + gap, y, halfW, labelH);
    outputCombo.setBounds (halfW + gap, y + labelH, halfW, comboH);
}
