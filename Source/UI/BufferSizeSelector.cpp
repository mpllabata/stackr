#include "BufferSizeSelector.h"

//==============================================================================
const int BufferSizeSelector::preferredSizes[] = { 32, 64, 128, 256, 512 };
const int BufferSizeSelector::numPreferred = 5;

//==============================================================================
BufferSizeSelector::BufferSizeSelector()
{
    label.setText ("Buffer Size", juce::dontSendNotification);
    label.setColour (juce::Label::textColourId, juce::Colour (0xffb0bec5));
    label.setFont (juce::FontOptions (13.0f));
    addAndMakeVisible (label);

    combo.setColour (juce::ComboBox::backgroundColourId,   juce::Colour (0xff0d0d1a));
    combo.setColour (juce::ComboBox::textColourId,          juce::Colours::white);
    combo.setColour (juce::ComboBox::outlineColourId,       juce::Colour (0xff37374a));
    combo.setColour (juce::ComboBox::buttonColourId,        juce::Colour (0xff1a1a2e));
    combo.setColour (juce::ComboBox::arrowColourId,         juce::Colour (0xff00e5ff));
    combo.setColour (juce::PopupMenu::backgroundColourId,   juce::Colour (0xff0d0d1a));
    combo.setColour (juce::PopupMenu::textColourId,          juce::Colours::white);
    combo.setColour (juce::PopupMenu::highlightedBackgroundColourId, juce::Colour (0xff1e3a5f));
    combo.setColour (juce::PopupMenu::highlightedTextColourId,       juce::Colours::white);
    combo.setTextWhenNothingSelected ("-- select --");

    combo.onChange = [this]
    {
        if (refreshing || deviceManager == nullptr)
            return;

        // Parse the selected text, e.g. "128 samples"
        juce::String text = combo.getText();
        int bufSize = text.getIntValue();
        if (bufSize <= 0)
            return;

        auto setup = deviceManager->getAudioDeviceSetup();
        setup.bufferSize = bufSize;
        deviceManager->setAudioDeviceSetup (setup, true);
    };

    addAndMakeVisible (combo);
}

BufferSizeSelector::~BufferSizeSelector()
{
    if (deviceManager != nullptr)
        deviceManager->removeChangeListener (this);
}

//==============================================================================
void BufferSizeSelector::setDeviceManager (juce::AudioDeviceManager* dm)
{
    if (deviceManager != nullptr)
        deviceManager->removeChangeListener (this);

    deviceManager = dm;

    if (deviceManager != nullptr)
    {
        deviceManager->addChangeListener (this);
        refreshBufferSizes();
    }
}

void BufferSizeSelector::refreshBufferSizes()
{
    if (deviceManager == nullptr)
        return;

    refreshing = true;
    combo.clear (juce::dontSendNotification);

    auto* device        = deviceManager->getCurrentAudioDevice();
    auto  setup         = deviceManager->getAudioDeviceSetup();
    int   currentBuffer = setup.bufferSize;

    if (device != nullptr)
    {
        auto available = device->getAvailableBufferSizes();

        // Intersect with preferred sizes
        juce::Array<int> toShow;
        for (int pref : preferredSizes)
            if (available.contains (pref))
                toShow.add (pref);

        // If no intersection, fall back to all available sizes
        if (toShow.isEmpty())
            toShow = available;

        toShow.sort();

        int selectedIdx = 0;
        for (int i = 0; i < toShow.size(); ++i)
        {
            int sz = toShow[i];
            combo.addItem (juce::String (sz) + " samples", i + 1);
            if (sz == currentBuffer)
                selectedIdx = i;
        }

        combo.setSelectedItemIndex (selectedIdx, juce::dontSendNotification);
    }
    else
    {
        // No device active -- show preferred sizes as a fallback
        for (int i = 0; i < numPreferred; ++i)
        {
            combo.addItem (juce::String (preferredSizes[i]) + " samples", i + 1);
            if (preferredSizes[i] == currentBuffer)
                combo.setSelectedItemIndex (i, juce::dontSendNotification);
        }
        // Default to 128 if nothing matched
        if (combo.getSelectedId() == 0)
            combo.setSelectedItemIndex (2, juce::dontSendNotification);  // 128
    }

    refreshing = false;
}

//==============================================================================
void BufferSizeSelector::resized()
{
    const int labelH = 18;
    const int comboH = 26;
    const int w      = getWidth();
    const int h      = getHeight();
    const int totalH = labelH + comboH;
    const int startY = (h - totalH) / 2;

    label.setBounds (0, startY,          w, labelH);
    combo.setBounds (0, startY + labelH, w, comboH);
}

void BufferSizeSelector::paint (juce::Graphics& /*g*/)
{
    // Transparent
}

//==============================================================================
void BufferSizeSelector::changeListenerCallback (juce::ChangeBroadcaster* /*source*/)
{
    refreshBufferSizes();
}
