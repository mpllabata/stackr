#include "DeviceSelector.h"

//==============================================================================
DeviceSelector::DeviceSelector()
{
    // Input label
    inputLabel.setText ("Input Device", juce::dontSendNotification);
    inputLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb0bec5));
    inputLabel.setFont (juce::FontOptions (13.0f));
    addAndMakeVisible (inputLabel);

    // Output label
    outputLabel.setText ("Output Device", juce::dontSendNotification);
    outputLabel.setColour (juce::Label::textColourId, juce::Colour (0xffb0bec5));
    outputLabel.setFont (juce::FontOptions (13.0f));
    addAndMakeVisible (outputLabel);

    // Input combo
    applyDarkStyle (inputCombo);
    inputCombo.onChange = [this]
    {
        if (refreshing || deviceManager == nullptr)
            return;

        auto setup = deviceManager->getAudioDeviceSetup();
        setup.inputDeviceName = inputCombo.getText();
        setup.useDefaultInputChannels = true;
        deviceManager->setAudioDeviceSetup (setup, true);
    };
    addAndMakeVisible (inputCombo);

    // Output combo
    applyDarkStyle (outputCombo);
    outputCombo.onChange = [this]
    {
        if (refreshing || deviceManager == nullptr)
            return;

        auto setup = deviceManager->getAudioDeviceSetup();
        setup.outputDeviceName = outputCombo.getText();
        setup.useDefaultOutputChannels = true;
        deviceManager->setAudioDeviceSetup (setup, true);
    };
    addAndMakeVisible (outputCombo);
}

DeviceSelector::~DeviceSelector()
{
    if (deviceManager != nullptr)
        deviceManager->removeChangeListener (this);
}

//==============================================================================
void DeviceSelector::setDeviceManager (juce::AudioDeviceManager* dm)
{
    if (deviceManager != nullptr)
        deviceManager->removeChangeListener (this);

    deviceManager = dm;

    if (deviceManager != nullptr)
    {
        deviceManager->addChangeListener (this);
        refreshDeviceLists();
    }
}

void DeviceSelector::refreshDeviceLists()
{
    if (deviceManager == nullptr)
        return;

    refreshing = true;

    auto* deviceType = deviceManager->getCurrentDeviceTypeObject();
    auto  setup      = deviceManager->getAudioDeviceSetup();

    if (deviceType != nullptr)
    {
        // Input devices
        auto inputNames = deviceType->getDeviceNames (true);
        inputCombo.clear (juce::dontSendNotification);
        for (int i = 0; i < inputNames.size(); ++i)
            inputCombo.addItem (inputNames[i], i + 1);

        // Select current input
        int inputIdx = inputNames.indexOf (setup.inputDeviceName);
        inputCombo.setSelectedItemIndex (inputIdx >= 0 ? inputIdx : 0,
                                         juce::dontSendNotification);

        // Output devices
        auto outputNames = deviceType->getDeviceNames (false);
        outputCombo.clear (juce::dontSendNotification);
        for (int i = 0; i < outputNames.size(); ++i)
            outputCombo.addItem (outputNames[i], i + 1);

        // Select current output
        int outputIdx = outputNames.indexOf (setup.outputDeviceName);
        outputCombo.setSelectedItemIndex (outputIdx >= 0 ? outputIdx : 0,
                                          juce::dontSendNotification);
    }
    else
    {
        inputCombo.clear (juce::dontSendNotification);
        inputCombo.addItem ("No devices found", 1);
        outputCombo.clear (juce::dontSendNotification);
        outputCombo.addItem ("No devices found", 1);
    }

    refreshing = false;
}

//==============================================================================
void DeviceSelector::resized()
{
    const int w = getWidth();
    const int h = getHeight();

    // Split into two equal halves with a gap
    const int gap     = 8;
    const int halfW   = (w - gap) / 2;
    const int labelH  = 18;
    const int comboH  = 26;
    const int totalH  = labelH + comboH;
    const int startY  = (h - totalH) / 2;

    inputLabel .setBounds (0,          startY,          halfW, labelH);
    inputCombo .setBounds (0,          startY + labelH, halfW, comboH);

    outputLabel.setBounds (halfW + gap, startY,          halfW, labelH);
    outputCombo.setBounds (halfW + gap, startY + labelH, halfW, comboH);
}

void DeviceSelector::paint (juce::Graphics& /*g*/)
{
    // Transparent -- MainComponent paints the background
}

//==============================================================================
void DeviceSelector::changeListenerCallback (juce::ChangeBroadcaster* /*source*/)
{
    refreshDeviceLists();
}

//==============================================================================
void DeviceSelector::applyDarkStyle (juce::ComboBox& box)
{
    // Dark background, light text, subtle border
    box.setColour (juce::ComboBox::backgroundColourId,   juce::Colour (0xff0d0d1a));
    box.setColour (juce::ComboBox::textColourId,          juce::Colours::white);
    box.setColour (juce::ComboBox::outlineColourId,       juce::Colour (0xff37374a));
    box.setColour (juce::ComboBox::buttonColourId,        juce::Colour (0xff1a1a2e));
    box.setColour (juce::ComboBox::arrowColourId,         juce::Colour (0xff00e5ff));
    box.setColour (juce::PopupMenu::backgroundColourId,   juce::Colour (0xff0d0d1a));
    box.setColour (juce::PopupMenu::textColourId,          juce::Colours::white);
    box.setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xff1e3a5f));
    box.setColour (juce::PopupMenu::highlightedTextColourId,       juce::Colours::white);
    box.setTextWhenNothingSelected ("-- select device --");
}
