#include "TrackRowComponent.h"

//==============================================================================
TrackRowComponent::TrackRowComponent (int idx)
    : trackIndex (idx)
{
    // ------------------------------------------------------------------
    // Track label: "1", "2", "3", "4"
    trackLabel.setText (juce::String (trackIndex + 1), juce::dontSendNotification);
    trackLabel.setColour (juce::Label::textColourId, juce::Colours::white);
    trackLabel.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    trackLabel.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (trackLabel);

    // ------------------------------------------------------------------
    // Waveform / loop track visualization
    addAndMakeVisible (loopTrack);

    // ------------------------------------------------------------------
    // Volume slider: horizontal, range 0.0 - 1.5, step 0.01, default 1.0
    volumeSlider.setSliderStyle (juce::Slider::LinearHorizontal);
    volumeSlider.setRange (0.0, 1.5, 0.01);
    volumeSlider.setValue (1.0, juce::dontSendNotification);
    volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    volumeSlider.setColour (juce::Slider::thumbColourId, juce::Colours::white);
    volumeSlider.onValueChange = [this]()
    {
        if (onVolumeChanged)
            onVolumeChanged (static_cast<float> (volumeSlider.getValue()));
    };
    addAndMakeVisible (volumeSlider);

    // ------------------------------------------------------------------
    // Mute button
    muteButton.onClick = [this]()
    {
        if (onMuteToggled)
            onMuteToggled();
    };
    addAndMakeVisible (muteButton);

    // ------------------------------------------------------------------
    // Solo button
    soloButton.onClick = [this]()
    {
        if (onSoloToggled)
            onSoloToggled();
    };
    addAndMakeVisible (soloButton);

    // ------------------------------------------------------------------
    // Multiplier button: cycles 1x -> 2x -> 4x -> 1x
    multiplierButton.setClickingTogglesState (false);
    multiplierButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2a2a3e));
    multiplierButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    multiplierButton.onClick = [this]()
    {
        if (currentMultiplier == 1)
            currentMultiplier = 2;
        else if (currentMultiplier == 2)
            currentMultiplier = 4;
        else
            currentMultiplier = 1;

        multiplierButton.setButtonText (juce::String (currentMultiplier) + "x");

        if (onMultiplierChanged)
            onMultiplierChanged (currentMultiplier);
    };
    multiplierButton.setVisible (false);  // hidden by default
    addAndMakeVisible (multiplierButton);
}

TrackRowComponent::~TrackRowComponent() {}

//==============================================================================
void TrackRowComponent::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds();

    // Background fill
    juce::Colour bgColour = isActive ? juce::Colour (0xff22223a)
                                     : juce::Colour (0xff1a1a2e);
    g.fillAll (bgColour);

    // Border
    if (isActive)
    {
        // Bright cyan/blue glow border (2px) for active track
        g.setColour (juce::Colour (0xff00d4ff));
        g.drawRect (bounds, 2);
    }
    else
    {
        // Subtle dark border (1px) for inactive tracks
        g.setColour (juce::Colour (0xff444466));
        g.drawRect (bounds, 1);
    }
}

//==============================================================================
void TrackRowComponent::resized()
{
    auto bounds = getLocalBounds().reduced (2);  // inset by border width

    const int labelW      = 30;
    const int muteW       = 30;
    const int soloW       = 30;
    const int volumeW     = 100;
    const int multiplierW = multiplierButton.isVisible() ? 44 : 0;
    const int margin      = 4;

    int x = bounds.getX();
    int y = bounds.getY();
    int h = bounds.getHeight();

    // Track label (left)
    trackLabel.setBounds (x, y, labelW, h);
    x += labelW + margin;

    // Waveform / loop track (takes majority of width)
    int rightSideW = muteW + margin + soloW + margin + volumeW + margin + multiplierW
                     + (multiplierW > 0 ? margin : 0);
    int loopW = bounds.getWidth() - labelW - margin - rightSideW;
    if (loopW < 40) loopW = 40;
    loopTrack.setBounds (x, y, loopW, h);
    x += loopW + margin;

    // Volume slider
    volumeSlider.setBounds (x, y, volumeW, h);
    x += volumeW + margin;

    // Mute button
    muteButton.setBounds (x, y + (h - 30) / 2, muteW, 30);
    x += muteW + margin;

    // Solo button
    soloButton.setBounds (x, y + (h - 30) / 2, soloW, 30);
    x += soloW + margin;

    // Multiplier button (only when visible)
    if (multiplierButton.isVisible() && multiplierW > 0)
        multiplierButton.setBounds (x, y + (h - 24) / 2, multiplierW, 24);
}

//==============================================================================
void TrackRowComponent::setActive (bool active)
{
    isActive = active;
    repaint();
}

void TrackRowComponent::setMuted (bool muted)
{
    muteButton.setToggleState (muted, juce::dontSendNotification);
    muteButton.repaint();
}

void TrackRowComponent::setSoloed (bool soloed)
{
    soloButton.setToggleState (soloed, juce::dontSendNotification);
    soloButton.repaint();
}

void TrackRowComponent::setVolume (float vol)
{
    volumeSlider.setValue (static_cast<double> (vol), juce::dontSendNotification);
}

void TrackRowComponent::setMultiplierVisible (bool visible)
{
    multiplierButton.setVisible (visible);
    resized();
}

//==============================================================================
// Delegate methods to LoopTrackComponent
//==============================================================================

void TrackRowComponent::updateLoopState (LoopState state, float progress,
                                         bool undoAvail, bool redoAvail,
                                         double nowMs)
{
    loopTrack.updateState (state, progress, undoAvail, redoAvail, nowMs);
}

void TrackRowComponent::startThumbnailRecording (double sampleRate)
{
    loopTrack.startThumbnailRecording (sampleRate);
}

void TrackRowComponent::feedThumbnail (const float* data, int64_t startSample,
                                       int numNewSamples)
{
    loopTrack.feedThumbnail (data, startSample, numNewSamples);
}

void TrackRowComponent::rebuildLayerThumbnails (
    const std::vector<juce::AudioBuffer<float>>& layers,
    int64_t loopLen, double sampleRate)
{
    loopTrack.rebuildLayerThumbnails (layers, loopLen, sampleRate);
}

void TrackRowComponent::flashClear()
{
    loopTrack.flashClear();
}
