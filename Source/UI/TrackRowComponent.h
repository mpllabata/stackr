#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include "LoopTrackComponent.h"

//==============================================================================
/**
    TrackRowComponent - A single track row composing LoopTrackComponent with
    inline per-track controls: volume slider, mute/solo icon buttons, track label,
    and optional loop-length multiplier button.

    Active track is highlighted with a cyan border.
    All callbacks are set by MainComponent and write to TrackState atomics.
*/
class TrackRowComponent : public juce::Component
{
public:
    //==========================================================================
    // Inner custom button classes for mute/solo icon rendering

    /** Speaker-icon toggle button. When toggled ON (muted): orange + strike-through.
        When OFF: light grey. */
    class MuteIconButton : public juce::Button
    {
    public:
        MuteIconButton() : juce::Button ("") { setClickingTogglesState (true); }

        void paintButton (juce::Graphics& g, bool /*isHighlighted*/, bool /*isDown*/) override
        {
            auto bounds = getLocalBounds().toFloat().reduced (4.0f);
            float w = bounds.getWidth();
            float h = bounds.getHeight();
            float x = bounds.getX();
            float y = bounds.getY();

            // Speaker body (small rectangle on left side)
            juce::Path speakerPath;
            float bodyW = w * 0.35f;
            float bodyH = h * 0.45f;
            float bodyY = y + (h - bodyH) / 2.0f;
            speakerPath.addRectangle (x, bodyY, bodyW, bodyH);

            // Speaker cone (triangle pointing right)
            speakerPath.addTriangle (x + bodyW,            bodyY - h * 0.15f,
                                     x + bodyW,            bodyY + bodyH + h * 0.15f,
                                     x + w * 0.72f,        y + h * 0.5f);

            juce::Colour iconColour = getToggleState() ? juce::Colours::orange
                                                       : juce::Colours::lightgrey;
            g.setColour (iconColour);
            g.fillPath (speakerPath);

            // Strike-through line when muted
            if (getToggleState())
            {
                g.setColour (juce::Colours::orange);
                g.drawLine (x + w * 0.1f, y + h * 0.85f,
                            x + w * 0.85f, y + h * 0.15f, 2.0f);
            }
        }

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MuteIconButton)
    };

    /** Headphone-icon toggle button. When toggled ON (soloed): yellow.
        When OFF: light grey. */
    class SoloIconButton : public juce::Button
    {
    public:
        SoloIconButton() : juce::Button ("") { setClickingTogglesState (true); }

        void paintButton (juce::Graphics& g, bool /*isHighlighted*/, bool /*isDown*/) override
        {
            auto bounds = getLocalBounds().toFloat().reduced (4.0f);
            float w = bounds.getWidth();
            float h = bounds.getHeight();
            float x = bounds.getX();
            float y = bounds.getY();

            juce::Colour iconColour = getToggleState() ? juce::Colours::yellow
                                                       : juce::Colours::lightgrey;
            g.setColour (iconColour);

            // Headphone band arc across top
            juce::Path bandPath;
            bandPath.addCentredArc (x + w * 0.5f, y + h * 0.45f,
                                    w * 0.42f, h * 0.35f,
                                    0.0f,
                                    juce::MathConstants<float>::pi,
                                    0.0f,
                                    true);
            g.strokePath (bandPath, juce::PathStrokeType (2.0f));

            // Left ear cup (small filled ellipse)
            g.fillEllipse (x + w * 0.04f, y + h * 0.52f, w * 0.22f, h * 0.34f);

            // Right ear cup (small filled ellipse)
            g.fillEllipse (x + w * 0.74f, y + h * 0.52f, w * 0.22f, h * 0.34f);
        }

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SoloIconButton)
    };

    //==========================================================================
    explicit TrackRowComponent (int trackIndex);
    ~TrackRowComponent() override;

    void paint (juce::Graphics& g) override;
    void resized() override;

    //==========================================================================
    // State setters
    void setActive (bool active);
    void setMuted (bool muted);
    void setSoloed (bool soloed);
    void setVolume (float vol);
    void setMultiplierVisible (bool visible);

    //==========================================================================
    // Delegate methods to LoopTrackComponent
    void updateLoopState (LoopState state, float progress, bool undoAvail, bool redoAvail,
                          double nowMs);
    void startThumbnailRecording (double sampleRate);
    void feedThumbnail (const float* data, int64_t startSample, int numNewSamples);
    void rebuildLayerThumbnails (const std::vector<juce::AudioBuffer<float>>& layers,
                                 int64_t loopLen, double sampleRate);
    void flashClear();

    //==========================================================================
    // Callbacks (set by MainComponent)
    std::function<void (float)> onVolumeChanged;
    std::function<void()>       onMuteToggled;
    std::function<void()>       onSoloToggled;
    std::function<void (int)>   onMultiplierChanged;

private:
    int trackIndex;
    bool isActive = false;
    int currentMultiplier = 1;

    LoopTrackComponent loopTrack;
    juce::Slider       volumeSlider;
    MuteIconButton     muteButton;
    SoloIconButton     soloButton;
    juce::Label        trackLabel;
    juce::TextButton   multiplierButton { "1x" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackRowComponent)
};
