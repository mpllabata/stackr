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

    /** Left-edge handle for drag-to-split sections: drag the row down past its block edge to split it
        into a new section below, drag it up to merge it into the section above. A plain click opens
        the same two choices as a menu (fallback for fiddly drags). */
    class SectionGrip : public juce::Component
    {
    public:
        std::function<void (int)> onMove;          ///< +1 = down (split / move below), -1 = up (merge)

        void paint (juce::Graphics& g) override
        {
            namespace th = miggy::theme;
            const auto c = (dragDir != 0 ? th::stateArmed : th::fgTertiary);
            g.setColour (c);
            const auto b = getLocalBounds().toFloat();
            for (int r = 0; r < 3; ++r)
                for (int col = 0; col < 2; ++col)
                    g.fillEllipse (b.getCentreX() - 5.0f + (float) col * 6.0f, b.getCentreY() - 8.0f + (float) r * 7.0f, 3.0f, 3.0f);
            if (dragDir != 0)
            {
                g.setFont (th::labelFont (11.0f, true));
                g.drawText (dragDir > 0 ? juce::CharPointer_UTF8 ("\xe2\x96\xbc") : juce::CharPointer_UTF8 ("\xe2\x96\xb2"),
                            getLocalBounds().removeFromTop (14), juce::Justification::centred);
            }
        }

        void mouseEnter (const juce::MouseEvent&) override { setMouseCursor (juce::MouseCursor::UpDownResizeCursor); }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            const int dir = directionFor (e.getDistanceFromDragStartY());
            if (dir != dragDir) { dragDir = dir; repaint(); }
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            const int dir = e.mouseWasDraggedSinceMouseDown() ? directionFor (e.getDistanceFromDragStartY()) : 0;
            dragDir = 0;
            repaint();
            if (dir != 0)
            {
                if (onMove) onMove (dir);
                return;
            }
            if (e.mouseWasDraggedSinceMouseDown())
                return;

            juce::PopupMenu m;
            m.addItem (1, "Split into new section below");
            m.addItem (2, "Merge into section above");
            m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                             [safe = juce::Component::SafePointer<SectionGrip> (this)] (int r)
                             {
                                 if (safe != nullptr && safe->onMove && r != 0)
                                     safe->onMove (r == 1 ? 1 : -1);
                             });
        }

    private:
        int directionFor (int dy) const
        {
            const int threshold = juce::jmax (30, (getParentComponent() != nullptr ? getParentComponent()->getHeight() : 60) * 6 / 10);
            return dy >= threshold ? 1 : (dy <= -threshold ? -1 : 0);
        }
        int dragDir = 0;
    };

    //==========================================================================
    explicit TrackRowComponent (int trackIndex);
    ~TrackRowComponent() override;

    void paint (juce::Graphics& g) override;
    void paintOverChildren (juce::Graphics& g) override;
    void resized() override;

    //==========================================================================
    // State setters
    void setActive (bool active);
    void setMuted (bool muted);
    void setSoloed (bool soloed);
    void setVolume (float vol);
    void setMultiplierVisible (bool visible);
    /** Dim the row when its (switching) section is not the one currently sounding. */
    void setSectionDimmed (bool dimmed);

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
    std::function<void (int)>   onSectionDrag;     ///< +1 split/move down, -1 merge/move up

private:
    int trackIndex;
    bool isActive = false;
    int currentMultiplier = 1;

    bool sectionDimmed = false;
    SectionGrip        sectionGrip;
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
