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

    /** Left-edge handle: drag the row onto another group block (or the "+ new group" zone) to move the track
        there. A plain click opens the track menu (Move to group ...). Reports raw gestures; MainComponent
        owns the drag logic (it knows the lane layout). */
    class GroupGrip : public juce::Component
    {
    public:
        enum class Phase { Begin, Drag, End, Click };
        std::function<void (Phase, juce::Point<int> screenPos)> onGesture;

        void paint (juce::Graphics& g) override
        {
            namespace th = miggy::theme;
            const bool hot = dragging || isMouseOver();
            g.setColour (hot ? th::stateArmed : th::fgTertiary);
            const auto b = getLocalBounds().toFloat();
            for (int r = 0; r < 3; ++r)
                for (int col = 0; col < 2; ++col)
                    g.fillEllipse (b.getCentreX() - 5.0f + (float) col * 6.0f, b.getCentreY() - 8.0f + (float) r * 7.0f, 3.0f, 3.0f);
        }

        void mouseEnter (const juce::MouseEvent&) override { setMouseCursor (juce::MouseCursor::DraggingHandCursor); repaint(); }
        void mouseExit (const juce::MouseEvent&) override { repaint(); }

        void mouseDown (const juce::MouseEvent&) override { dragging = false; }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
                return;
            if (! dragging)
            {
                if (e.getDistanceFromDragStart() < 4)
                    return;
                dragging = true;
                if (onGesture) onGesture (Phase::Begin, e.getScreenPosition());
                repaint();
            }
            if (onGesture) onGesture (Phase::Drag, e.getScreenPosition());
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu())
                return;
            const bool wasDragging = dragging;
            dragging = false;
            repaint();
            if (onGesture) onGesture (wasDragging ? Phase::End : Phase::Click, e.getScreenPosition());
        }

    private:
        bool dragging = false;
    };

    //==========================================================================
    explicit TrackRowComponent (int trackIndex);
    ~TrackRowComponent() override;

    void paint (juce::Graphics& g) override;
    void paintOverChildren (juce::Graphics& g) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent& e) override;

    //==========================================================================
    // State setters
    void setActive (bool active);
    void setMuted (bool muted);
    void setSoloed (bool soloed);
    void setVolume (float vol);
    void setMultiplierVisible (bool visible);
    /** Dim the row (animated, ~200 ms) when its exclusive/step group is not the live one. */
    void setGroupDimmed (bool dimmed);
    /** Draw the row as picked up while it is being dragged to another group. */
    void setLifted (bool lifted);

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
    std::function<void (GroupGrip::Phase, juce::Point<int>)> onGripGesture;   ///< drag-to-group gestures (screen coordinates)
    std::function<void()>       onContextMenu;     ///< right-click anywhere on the row, or a click on the grip

private:
    int trackIndex;
    bool isActive = false;
    int currentMultiplier = 1;

    bool groupDimmed = false;
    bool lifted = false;
    float dimAlpha = 0.0f;
    juce::VBlankAnimatorUpdater dimAnimatorUpdater { this };
    juce::Animator dimAnimator { juce::ValueAnimatorBuilder{}.build() };
    GroupGrip          groupGrip;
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
