#include "MainComponent.h"

//==============================================================================
MainComponent::MainComponent()
{
    // Initialise the audio engine -- restores saved device state, starts callback
    audioEngine.initialise();

    // ------------------------------------------------------------------
    // Title label
    titleLabel.setText ("Miggy Loops", juce::dontSendNotification);
    titleLabel.setColour (juce::Label::textColourId, juce::Colours::white);
    titleLabel.setFont (juce::FontOptions (36.0f, juce::Font::bold));
    titleLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (titleLabel);

    // ------------------------------------------------------------------
    // Device selectors (input + output)
    deviceSelector.setDeviceManager (&audioEngine.getDeviceManager());
    addAndMakeVisible (deviceSelector);

    // Buffer size selector
    bufferSizeSelector.setDeviceManager (&audioEngine.getDeviceManager());
    addAndMakeVisible (bufferSizeSelector);

    // ------------------------------------------------------------------
    // Gain knobs -- constructed here so AudioState atomics are already valid
    inputGainKnob   = std::make_unique<GainKnob> ("Input Gain",
                                                   &audioEngine.getAudioState().inputGain);
    monitorVolumeKnob = std::make_unique<GainKnob> ("Monitor",
                                                     &audioEngine.getAudioState().monitorGain);
    addAndMakeVisible (*inputGainKnob);
    addAndMakeVisible (*monitorVolumeKnob);

    // ------------------------------------------------------------------
    // Input meter
    addAndMakeVisible (inputMeter);

    // Latency display
    addAndMakeVisible (latencyDisplay);

    // Glitch indicator
    addAndMakeVisible (glitchIndicator);

    // ------------------------------------------------------------------
    // "No device" message label
    noDeviceLabel.setText ("Connect an audio interface to get started",
                           juce::dontSendNotification);
    noDeviceLabel.setColour (juce::Label::textColourId, juce::Colour (0xffff8f00));  // amber
    noDeviceLabel.setFont (juce::FontOptions (18.0f, juce::Font::bold));
    noDeviceLabel.setJustificationType (juce::Justification::centred);
    noDeviceLabel.setVisible (false);
    addAndMakeVisible (noDeviceLabel);

    // ------------------------------------------------------------------
    // Poll audio state at 30 fps for smooth UI updates
    startTimerHz (30);

    // Set size LAST -- triggers resized() which requires all components to exist
    setSize (800, 600);
}

MainComponent::~MainComponent()
{
    stopTimer();
    audioEngine.shutdown();
}

//==============================================================================
void MainComponent::timerCallback()
{
    auto& state = audioEngine.getAudioState();

    // Read connection state
    displayConnected = state.deviceConnected.load (std::memory_order_relaxed);

    // Read and decay peak level (exchange to 0; decay handled in InputMeterComponent)
    float newPeak = state.inputPeakLevel.exchange (0.0f, std::memory_order_relaxed);
    inputMeter.setPeak (newPeak);

    // Read round-trip latency
    displayLatencyMs = state.roundTripLatencyMs.load (std::memory_order_relaxed);
    latencyDisplay.setLatencyMs (displayLatencyMs);

    // Check CPU and glitch flag
    double cpuUsage  = audioEngine.getDeviceManager().getCpuUsage();
    bool glitchFlag  = state.glitchDetected.exchange (false, std::memory_order_relaxed);
    if (cpuUsage > 0.85 || glitchFlag)
        glitchIndicator.flash();

    // Show/hide "no device" label and meter based on connection
    noDeviceLabel.setVisible (!displayConnected);
    inputMeter   .setVisible ( displayConnected);
    latencyDisplay.setVisible ( displayConnected);

    // Trigger a repaint for the background (title, status)
    repaint();
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    // Dark navy background
    g.fillAll (juce::Colour (0xff1a1a2e));
}

//==============================================================================
void MainComponent::resized()
{
    const int w      = getWidth();
    const int h      = getHeight();
    const int margin = 20;

    // ------------------------------------------------------------------
    // Row heights and positions
    const int titleH    = 50;
    const int deviceH   = 60;   // label + combo
    const int bufferH   = 50;   // label + combo
    const int meterH    = h - titleH - deviceH - bufferH - margin * 5 - 80;
    const int knobH     = 80;
    const int glitchSz  = 16;

    int y = margin;

    // ------------------------------------------------------------------
    // Title (left-aligned) + glitch indicator (right)
    titleLabel.setBounds (margin, y, w - margin * 2 - glitchSz - 8, titleH);
    glitchIndicator.setBounds (w - margin - glitchSz, y + (titleH - glitchSz) / 2,
                               glitchSz, glitchSz);
    y += titleH + margin / 2;

    // ------------------------------------------------------------------
    // Device selectors -- full width
    deviceSelector.setBounds (margin, y, w - margin * 2, deviceH);
    y += deviceH + margin / 2;

    // ------------------------------------------------------------------
    // Buffer size selector (left third) + latency display (right two-thirds)
    const int bufferW   = (w - margin * 2) / 3;
    const int latencyW  = w - margin * 2 - bufferW - 8;

    bufferSizeSelector.setBounds (margin, y, bufferW, bufferH);
    latencyDisplay.setBounds (margin + bufferW + 8, y + (bufferH - 20) / 2, latencyW, 20);
    y += bufferH + margin / 2;

    // ------------------------------------------------------------------
    // Center area: meter (left) + input gain knob + monitor knob (right)
    const int meterW    = 28;
    const int knobW     = (w - margin * 2 - meterW - 12) / 2;

    // Only show meter/knobs when device connected (layout is always set)
    int centerH = std::max (meterH, knobH);
    centerH     = std::max (centerH, 80);

    inputMeter.setBounds (margin, y, meterW, centerH);
    inputGainKnob->setBounds   (margin + meterW + 12,             y + (centerH - knobH) / 2,
                                 knobW, knobH);
    monitorVolumeKnob->setBounds (margin + meterW + 12 + knobW + 8, y + (centerH - knobH) / 2,
                                   knobW, knobH);
    y += centerH + margin / 2;

    // ------------------------------------------------------------------
    // "No device" label -- centred in the lower half
    noDeviceLabel.setBounds (margin, h / 3, w - margin * 2, 40);
}
