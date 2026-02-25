#include "MainComponent.h"

//==============================================================================
MainComponent::MainComponent()
{
    setSize (800, 600);

    // Initialise the audio engine -- restores saved device state, starts callback
    audioEngine.initialise();

    // Poll audio state at 30 fps for smooth UI updates
    startTimerHz (30);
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

    // Read device name from device manager (message thread safe)
    if (auto* device = audioEngine.getDeviceManager().getCurrentAudioDevice())
        displayDeviceName = device->getName();
    else
        displayDeviceName = {};

    // Read sample rate and buffer size
    displaySampleRate = state.currentSampleRate.load (std::memory_order_relaxed);
    displayBufferSize = state.currentBufferSize.load (std::memory_order_relaxed);

    // Read round-trip latency
    displayLatencyMs = state.roundTripLatencyMs.load (std::memory_order_relaxed);

    // Read and decay peak level (exchange to 0 for natural decay between frames)
    float newPeak = state.inputPeakLevel.exchange (0.0f, std::memory_order_relaxed);
    // Simple peak hold: keep higher of new peak or decayed previous value
    displayPeakLevel = std::max (newPeak, displayPeakLevel * 0.85f);

    // Check for glitch flag (audio callback or error handler sets this)
    double cpuUsage = audioEngine.getDeviceManager().getCpuUsage();
    bool glitchFlag = state.glitchDetected.exchange (false, std::memory_order_relaxed);
    displayGlitch = (cpuUsage > 0.85) || glitchFlag;
    displayCpuUsage = cpuUsage;

    repaint();
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    // Dark navy/charcoal background
    g.fillAll (juce::Colour (0xff1a1a2e));

    const int w = getWidth();
    const int h = getHeight();
    const int margin = 24;
    int y = margin;

    // ------------------------------------------------------------------
    // Title
    g.setColour (juce::Colours::white);
    g.setFont (juce::FontOptions (40.0f, juce::Font::bold));
    g.drawText ("Miggy Loops", margin, y, w - margin * 2, 50, juce::Justification::left, false);
    y += 60;

    // ------------------------------------------------------------------
    // Device connection status
    if (displayConnected && displayDeviceName.isNotEmpty())
    {
        g.setColour (juce::Colour (0xff00e676));  // bright green
        g.setFont (juce::FontOptions (18.0f));
        g.drawText ("Audio Device: " + displayDeviceName,
                    margin, y, w - margin * 2, 28, juce::Justification::left, false);
        y += 36;

        // Sample rate and buffer size
        g.setColour (juce::Colour (0xffb0bec5));  // light grey
        g.setFont (juce::FontOptions (15.0f));

        juce::String srStr = juce::String (static_cast<int> (displaySampleRate / 1000))
                             + "." + juce::String (static_cast<int> (displaySampleRate) % 1000 / 100)
                             + " kHz";
        g.drawText ("Sample Rate: " + srStr + "     Buffer: " + juce::String (displayBufferSize) + " samples",
                    margin, y, w - margin * 2, 24, juce::Justification::left, false);
        y += 32;

        // Round-trip latency
        g.setFont (juce::FontOptions (15.0f));
        juce::String latStr = "~" + juce::String (displayLatencyMs, 1) + " ms";
        g.drawText ("Round-trip latency: " + latStr,
                    margin, y, w - margin * 2, 24, juce::Justification::left, false);
        y += 32;

        // CPU usage
        g.setColour (displayGlitch ? juce::Colour (0xffff5252) : juce::Colour (0xffb0bec5));
        g.drawText ("CPU: " + juce::String (static_cast<int> (displayCpuUsage * 100)) + "%"
                    + (displayGlitch ? "  [GLITCH DETECTED]" : ""),
                    margin, y, w - margin * 2, 24, juce::Justification::left, false);
        y += 40;

        // Input peak level meter (text-based; proper meter component in Plan 03)
        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (14.0f));
        g.drawText ("Input Peak:", margin, y, 120, 24, juce::Justification::left, false);

        // Draw a simple bar
        const int barX = margin + 130;
        const int barW = w - margin * 2 - 140;
        const int barH = 20;

        g.setColour (juce::Colour (0xff263238));
        g.fillRect (barX, y + 2, barW, barH);

        if (displayPeakLevel > 0.001f)
        {
            float clampedPeak = std::min (displayPeakLevel, 1.0f);
            juce::Colour barColour = (displayPeakLevel > 0.9f) ? juce::Colour (0xffff5252) :  // red near clip
                                     (displayPeakLevel > 0.6f) ? juce::Colour (0xffffab40) :  // amber mid-high
                                                                  juce::Colour (0xff00e676);   // green normal
            g.setColour (barColour);
            g.fillRect (barX, y + 2, static_cast<int> (barW * clampedPeak), barH);
        }

        // Peak dB value
        g.setColour (juce::Colour (0xffb0bec5));
        float dbVal = (displayPeakLevel > 0.0001f) ? 20.0f * std::log10 (displayPeakLevel) : -96.0f;
        g.drawText (juce::String (dbVal, 1) + " dBFS",
                    barX + barW + 8, y, 80, 24, juce::Justification::left, false);

        y += 40;
    }
    else
    {
        // No interface connected -- show prominent connection prompt
        g.setColour (juce::Colour (0xffff8f00));  // amber
        g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
        g.drawText ("Connect an audio interface to get started",
                    margin, y, w - margin * 2, 32, juce::Justification::left, false);
        y += 48;

        g.setColour (juce::Colour (0xff78909c));  // blue-grey
        g.setFont (juce::FontOptions (14.0f));
        g.drawText ("Plug in your audio interface, then re-launch the app or wait for auto-detection.",
                    margin, y, w - margin * 2, 24, juce::Justification::left, false);
    }
}

void MainComponent::resized()
{
    // No child components in this plan
}
