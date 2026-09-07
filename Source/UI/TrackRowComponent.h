#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_animation/juce_animation.h>
#include <functional>
#include "LoopTrackComponent.h"
#include "ReelPlayhead.h"
#include "Theme.h"

//==============================================================================
/**
    TrackRowComponent - A single track row composing a lane of:
    reel playhead · waveform · vertical fader · mute/solo · state label ·
    multiplier (when applicable).

    Active track is highlighted with a warm oxide glow border
    (miggy::theme::lineActiveGlow) that glides in/out via a 120ms animation.
    All callbacks are set by MainComponent and write to TrackState atomics.
*/
class TrackRowComponent : public juce::Component
{
public:
    //==========================================================================
    // Inner custom button classes for mute/solo icon rendering

    /** Deck-switch toggle button: a filled rounded-rect with a bgLane
        background, a state-coloured outline, and an "M" label. When toggled
        ON (muted): outline/label in stateOverdub at full alpha. When OFF:
        outline/label in fgSecondary at reduced alpha. */
    class MuteIconButton : public juce::Button
    {
    public:
        MuteIconButton() : juce::Button ("") { setClickingTogglesState (true); }

        void paintButton (juce::Graphics& g, bool /*isHighlighted*/, bool /*isDown*/) override
        {
            auto bounds = getLocalBounds().toFloat().reduced (3.0f);
            const bool on = getToggleState();
            const auto colour = on ? miggy::theme::stateOverdub : miggy::theme::fgSecondary;

            g.setColour (miggy::theme::bgLane);
            g.fillRoundedRectangle (bounds, miggy::theme::radius4);
            g.setColour (colour.withAlpha (on ? 1.0f : 0.5f));
            g.drawRoundedRectangle (bounds, miggy::theme::radius4, 1.5f);

            g.setFont (miggy::theme::labelFont (9.0f, true));
            g.drawText ("M", bounds, juce::Justification::centred);
        }

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MuteIconButton)
    };

    /** Deck-switch toggle button: a filled rounded-rect with a bgLane
        background, a state-coloured outline, and an "S" label. When toggled
        ON (soloed): outline/label in stateArmed at full alpha. When OFF:
        outline/label in fgSecondary at reduced alpha. */
    class SoloIconButton : public juce::Button
    {
    public:
        SoloIconButton() : juce::Button ("") { setClickingTogglesState (true); }

        void paintButton (juce::Graphics& g, bool /*isHighlighted*/, bool /*isDown*/) override
        {
            auto bounds = getLocalBounds().toFloat().reduced (3.0f);
            const bool on = getToggleState();
            const auto colour = on ? miggy::theme::stateArmed : miggy::theme::fgSecondary;

            g.setColour (miggy::theme::bgLane);
            g.fillRoundedRectangle (bounds, miggy::theme::radius4);
            g.setColour (colour.withAlpha (on ? 1.0f : 0.5f));
            g.drawRoundedRectangle (bounds, miggy::theme::radius4, 1.5f);

            g.setFont (miggy::theme::labelFont (9.0f, true));
            g.drawText ("S", bounds, juce::Justification::centred);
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

    ReelPlayhead       reelPlayhead;
    LoopTrackComponent loopTrack;
    juce::Slider       volumeSlider;
    MuteIconButton     muteButton;
    SoloIconButton     soloButton;
    juce::TextButton   multiplierButton { "1x" };

    // Message-thread-only lane-select highlight glide. As with ReelPlayhead,
    // a VBlankAnimatorUpdater is required to actually advance the animator --
    // it isn't self-driving once built/started.
    juce::VBlankAnimatorUpdater selectAnimatorUpdater { this };
    // juce::Animator has no default constructor; seed with an idle,
    // never-started placeholder Animator until the first setActive() call.
    juce::Animator selectGlideAnimator { juce::ValueAnimatorBuilder{}.build() };
    float selectAlpha = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackRowComponent)
};
