#include "DeviceSelector.h"
#include "Theme.h"

//==============================================================================
DeviceSelector::DeviceSelector()
{
    // Input label
    inputLabel.setText ("Input Device", juce::dontSendNotification);
    inputLabel.setColour (juce::Label::textColourId, miggy::theme::fgTertiary);
    inputLabel.setFont (miggy::theme::labelFont (10.0f));
    addAndMakeVisible (inputLabel);

    // Output label
    outputLabel.setText ("Output Device", juce::dontSendNotification);
    outputLabel.setColour (juce::Label::textColourId, miggy::theme::fgTertiary);
    outputLabel.setFont (miggy::theme::labelFont (10.0f));
    addAndMakeVisible (outputLabel);

    // Input combo
    applyDarkStyle (inputCombo);
    inputCombo.onChange = [this]
    {
        if (refreshing || deviceManager == nullptr)
            return;

        applyOrConfirm (true, inputCombo.getText());
    };
    addAndMakeVisible (inputCombo);

    // Output combo
    applyDarkStyle (outputCombo);
    outputCombo.onChange = [this]
    {
        if (refreshing || deviceManager == nullptr)
            return;

        applyOrConfirm (false, outputCombo.getText());
    };
    addAndMakeVisible (outputCombo);
}

// APP-H1: a device switch may reopen at another sample rate, which clears the loops. Ask first while loops exist.
// `isInput`: which name changed. On confirm the CURRENT setup is re-read and only that name is overlaid (the setup may have
// changed while the dialog was open).
void DeviceSelector::applyOrConfirm (bool isInput, const juce::String& deviceName)
{
    const auto apply = [] (DeviceSelector& self, bool input, const juce::String& name)
    {
        auto setup = self.deviceManager->getAudioDeviceSetup();
        if (input) { setup.inputDeviceName = name;  setup.useDefaultInputChannels = true; }
        else       { setup.outputDeviceName = name; setup.useDefaultOutputChannels = true; }
        const auto err = self.deviceManager->setAudioDeviceSetup (setup, true);
        if (err.isNotEmpty() && self.onError != nullptr)
            self.onError ("Could not open " + name + ": " + err);
        self.refreshDeviceLists();   // show what is actually selected now (the open may have failed)
    };

    if (hasLoops == nullptr || ! hasLoops())
    {
        apply (*this, isInput, deviceName);
        return;
    }

    juce::Component::SafePointer<DeviceSelector> safe (this);
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions::makeOptionsOkCancel (
            juce::MessageBoxIconType::WarningIcon, "Change audio device?",
            "Switching device restarts audio. If the new device runs at a different sample rate, your recorded loops "
            "are cleared (same rate: they are kept, stopped).",
            "Change anyway", "Keep loops"),
        [safe, apply, isInput, deviceName] (int result)
        {
            if (safe == nullptr || safe->deviceManager == nullptr)
                return;
            if (result == 1)
                apply (*safe, isInput, deviceName);
            else
                safe->refreshDeviceLists();   // put the combo back on the current device
        });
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
    box.setColour (juce::ComboBox::backgroundColourId, miggy::theme::bgLane);
    box.setColour (juce::ComboBox::textColourId, miggy::theme::fgSecondary);
    box.setColour (juce::ComboBox::outlineColourId, miggy::theme::lineHairline);
    box.setColour (juce::ComboBox::arrowColourId, miggy::theme::fgTertiary);
    box.setTextWhenNothingSelected ("-- select device --");
}
