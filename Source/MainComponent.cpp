#include "MainComponent.h"

//==============================================================================
MainComponent::MainComponent()
{
    setSize (800, 600);
}

MainComponent::~MainComponent()
{
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    // Dark navy/charcoal background per dark theme decision
    g.fillAll (juce::Colour (0xff1a1a2e));

    // Draw placeholder text centered in white
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (48.0f, juce::Font::bold));
    g.drawText ("Miggy Loops", getLocalBounds(), juce::Justification::centred, true);
}

void MainComponent::resized()
{
    // No child components yet
}
