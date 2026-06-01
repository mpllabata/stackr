#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Audio/LoopEngine.h"

//==============================================================================
/**
    LoopTrackComponent - Visualizes the loop track state.

    Displays per-layer waveforms with distinct opacity (base=40%, overdub=75%),
    a progress bar, state-coloured border, recording pulse animation, and a
    clear flash effect.

    All methods are called from the message thread.
*/
class LoopTrackComponent : public juce::Component
{
public:
    LoopTrackComponent();
    ~LoopTrackComponent() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

    // Called from MainComponent::timerCallback with a monotonic timestamp in milliseconds.
    void updateState (LoopState state, float playbackFraction,
                      bool undoAvail, bool redoAvail, double nowMs);

    // Called when recording starts -- reset all layer thumbnails
    void startThumbnailRecording (double sampleRate);

    // Called from timerCallback during recording to feed new samples to the
    // active recording thumbnail (layerThumbnails[0] during initial recording)
    void feedThumbnail (const float* data, int64_t startSample, int numNewSamples);

    // Rebuild all layer thumbnails from LoopEngine's layerSnapshots.
    // Call this after: stopRecordingAndPlay, stopOverdub, undoOverdub, redoOverdub.
    // layerBuffers: reference to LoopEngine::getLayerSnapshots()
    // loopLengthSamples: LoopEngine::getLoopLengthSamples()
    // sampleRate: LoopEngine::getCurrentSampleRate()
    void rebuildLayerThumbnails (const std::vector<juce::AudioBuffer<float>>& layerBuffers,
                                 int64_t loopLengthSamples, double sampleRate);

    // Flash effect for clear confirmation
    void flashClear();

private:
    LoopState currentState = LoopState::Empty;
    float progressFraction = 0.0f;

    // Per-layer waveform display (user decision: each layer visually distinct)
    // Index 0 = base recording (40% opacity), Index 1 = overdub layer (75% opacity)
    // Max 2 entries, matching single-level undo depth in LoopEngine.
    juce::AudioFormatManager formatManager;
    juce::AudioThumbnailCache thumbnailCache { 2 }; // cache for 2 thumbnails
    std::vector<std::unique_ptr<juce::AudioThumbnail>> layerThumbnails;
    double thumbnailSampleRate = 44100.0;
    int64_t thumbnailLoopLength = 0;

    // Opacity for each layer index (index 0 = base, index 1 = overdub)
    static constexpr float LAYER_OPACITY_BASE    = 0.40f;
    static constexpr float LAYER_OPACITY_OVERDUB = 0.75f;

    // Recording pulse animation. Rate matches the previous 30 fps step tuning.
    static constexpr float kPulseMinAlpha = 0.15f;
    static constexpr float kPulseMaxAlpha = 0.40f;
    static constexpr float kPulseInitialAlpha = 1.0f;
    static constexpr float kPulseAlphaStepAt30Fps = 0.06f;
    static constexpr double kReferenceFrameMs = 1000.0 / 30.0;
    float pulseAlpha = kPulseInitialAlpha;
    float pulseDirection = -1.0f;
    double lastPulseUpdateMs = 0.0;

    // Clear flash
    bool isFlashing = false;
    double clearFlashEndMs = 0.0;
    static constexpr double kClearFlashDurationMs = 200.0;

    juce::Colour getStateColour() const;
    juce::Colour getStateBorderColour() const;
    float getLayerOpacity (int layerIndex) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LoopTrackComponent)
};
