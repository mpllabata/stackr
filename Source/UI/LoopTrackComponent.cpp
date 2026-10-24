#include "LoopTrackComponent.h"
#include "Theme.h"

//==============================================================================
LoopTrackComponent::LoopTrackComponent()
{
    formatManager.registerBasicFormats();
}

LoopTrackComponent::~LoopTrackComponent() {}

//==============================================================================
void LoopTrackComponent::updateState (LoopState state, float playbackFraction,
                                      bool /*undoAvail*/, bool /*redoAvail*/, double nowMs)
{
    currentState = state;
    progressFraction = playbackFraction;

    // Advance pulse animation during recording
    if (currentState == LoopState::Recording || currentState == LoopState::Armed)
    {
        if (lastPulseUpdateMs <= 0.0)
            lastPulseUpdateMs = nowMs;

        const double elapsedMs = juce::jlimit (0.0, 250.0, nowMs - lastPulseUpdateMs);
        const float alphaDelta = static_cast<float> (elapsedMs / kReferenceFrameMs)
                                 * kPulseAlphaStepAt30Fps;
        pulseAlpha += alphaDelta * pulseDirection;

        if (pulseDirection < 0.0f && pulseAlpha <= kPulseMinAlpha)
        {
            pulseAlpha = kPulseMinAlpha + (kPulseMinAlpha - pulseAlpha);
            pulseDirection = 1.0f;
        }
        else if (pulseDirection > 0.0f && pulseAlpha >= kPulseMaxAlpha)
        {
            pulseAlpha = kPulseMaxAlpha - (pulseAlpha - kPulseMaxAlpha);
            pulseDirection = -1.0f;
        }

        pulseAlpha = juce::jlimit (kPulseMinAlpha, kPulseInitialAlpha, pulseAlpha);
        lastPulseUpdateMs = nowMs;
    }
    else
    {
        lastPulseUpdateMs = 0.0;
    }

    // Handle flash animation
    isFlashing = nowMs < clearFlashEndMs;

    repaint();
}

//==============================================================================
void LoopTrackComponent::startThumbnailRecording (double sampleRate)
{
    layerThumbnails.clear();

    layerThumbnails.push_back (std::make_unique<juce::AudioThumbnail> (512, formatManager, thumbnailCache));

    int64_t maxSamples = static_cast<int64_t> (sampleRate * 60.0 * 5.0);
    layerThumbnails[0]->reset (1, sampleRate, maxSamples);

    thumbnailSampleRate = sampleRate;
}

//==============================================================================
void LoopTrackComponent::feedThumbnail (const float* data, int64_t startSample, int numNewSamples)
{
    if (layerThumbnails.empty())
        return;

    // Safety: const_cast is safe here because AudioThumbnail::addBlock reads the data
    // (does not modify it). The const input pointer is the correct semantic ownership.
    float* mutableData = const_cast<float*> (data);
    juce::AudioBuffer<float> tempBuffer (&mutableData, 1, numNewSamples);

    layerThumbnails[0]->addBlock (startSample, tempBuffer, 0, numNewSamples);
}

//==============================================================================
void LoopTrackComponent::rebuildLayerThumbnails (
    const std::vector<juce::AudioBuffer<float>>& layerBuffers,
    int64_t loopLengthSamples,
    double sampleRate)
{
    layerThumbnails.clear();

    for (int i = 0; i < (int) layerBuffers.size(); ++i)
    {
        layerThumbnails.push_back (
            std::make_unique<juce::AudioThumbnail> (512, formatManager, thumbnailCache));

        layerThumbnails[i]->reset (1, sampleRate, loopLengthSamples);

        // Create a non-owning view of the source buffer's channel 0 data
        const float* srcData = layerBuffers[i].getReadPointer (0);
        // const_cast: addBlock requires non-const pointer but only reads the data
        float* mutableData = const_cast<float*> (srcData);
        juce::AudioBuffer<float> tempBuffer (&mutableData, 1, (int) loopLengthSamples);

        layerThumbnails[i]->addBlock (0, tempBuffer, 0, (int) loopLengthSamples);
    }

    thumbnailSampleRate = sampleRate;
    thumbnailLoopLength = loopLengthSamples;
}

//==============================================================================
void LoopTrackComponent::flashClear()
{
    layerThumbnails.clear();
    isFlashing = true;
    clearFlashEndMs = juce::Time::getMillisecondCounterHiRes() + kClearFlashDurationMs;
}

//==============================================================================
float LoopTrackComponent::getLayerOpacity (int layerIndex) const
{
    if (layerIndex == 0)
        return LAYER_OPACITY_BASE;
    if (layerIndex == 1)
        return LAYER_OPACITY_OVERDUB;
    return LAYER_OPACITY_OVERDUB;
}

//==============================================================================
juce::Colour LoopTrackComponent::getStateColour() const
{
    return miggy::theme::stateColour (currentState);
}

juce::Colour LoopTrackComponent::getStateBorderColour() const
{
    // Same colour as getStateColour() -- no alpha/darkness variation in the
    // existing logic, so preserve that shape exactly (re-sourced from Theme
    // via getStateColour(), not a separate literal).
    return getStateColour();
}

//==============================================================================
void LoopTrackComponent::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds();

    // 1. Background
    g.setColour (miggy::theme::bgLane);
    g.fillRect (bounds);

    // 2. State color border (2px)
    g.setColour (getStateBorderColour());
    g.drawRect (bounds, 2);

    // 3. Layered waveform area (~70% of height, centered)
    const bool shouldDrawWaveform = (currentState != LoopState::Recording && currentState != LoopState::Armed)
                                    && !layerThumbnails.empty();
    if (shouldDrawWaveform)
    {
        const int waveH = (int) (bounds.getHeight() * 0.70f);
        const int waveY = bounds.getY() + (bounds.getHeight() - waveH) / 2;
        juce::Rectangle<int> waveArea (bounds.getX(), waveY, bounds.getWidth(), waveH);

        // Draw each layer bottom-to-top (index 0 first, index 1 on top)
        for (int i = 0; i < (int) layerThumbnails.size(); ++i)
        {
            float opacity = getLayerOpacity (i);
            g.setColour (miggy::theme::stateColour (currentState).withAlpha (opacity));

            double duration = thumbnailSampleRate > 0.0
                ? static_cast<double> (thumbnailLoopLength) / thumbnailSampleRate
                : 0.0;

            if (duration > 0.0)
            {
                layerThumbnails[i]->drawChannel (g,
                    waveArea.toFloat().toNearestInt(),
                    0.0, duration,
                    0, 1.0f);
            }
        }
    }

    // 4. Progress bar (bottom 8px, fills left-to-right)
    {
        const int barH = 8;
        juce::Rectangle<int> barArea (bounds.getX(), bounds.getBottom() - barH,
                                      bounds.getWidth(), barH);
        g.setColour (miggy::theme::lineHairline);
        g.fillRect (barArea);

        if (progressFraction > 0.0f)
        {
            int fillW = (int) (barArea.getWidth() * progressFraction);
            g.setColour (getStateColour());
            g.fillRect (barArea.withWidth (fillW));
        }
    }

    // 5. Recording pulse overlay
    if (currentState == LoopState::Recording || currentState == LoopState::Armed)
    {
        g.setColour (getStateColour().withAlpha (pulseAlpha));
        g.fillRect (bounds);
    }

    // 6. Clear flash
    if (isFlashing)
    {
        g.setColour (miggy::theme::fgPrimary.withAlpha (0.6f));
        g.fillRect (bounds);
    }

    // 7. State label (top-right, 12px bold)
    {
        juce::String stateText;
        switch (currentState)
        {
            case LoopState::Recording:   stateText = "RECORDING";  break;
            case LoopState::Playing:     stateText = "PLAYING";    break;
            case LoopState::Overdubbing: stateText = "OVERDUB";    break;
            case LoopState::Stopped:     stateText = "STOPPED";    break;
            case LoopState::Armed:       stateText = "WAITING";    break;
            case LoopState::Empty:
            default:                     stateText = "";           break;
        }

        if (stateText.isNotEmpty())
        {
            g.setColour (getStateColour());
            g.setFont (miggy::theme::labelFont (12.0f, true));
            g.drawText (stateText,
                        bounds.getRight() - 90, bounds.getY() + 4,
                        86, 16,
                        juce::Justification::centredRight,
                        false);
        }
    }

    // 8. Layer count badge (top-left, shown when 2 layers present)
    if ((int) layerThumbnails.size() >= 2)
    {
        g.setColour (miggy::theme::fgPrimary.withAlpha (LAYER_OPACITY_OVERDUB));
        g.setFont (miggy::theme::labelFont (12.0f, true));
        g.drawText ("x2",
                    bounds.getX() + 6, bounds.getY() + 4,
                    30, 16,
                    juce::Justification::centredLeft,
                    false);
    }
}

//==============================================================================
void LoopTrackComponent::resized()
{
    // No child components to position
}
