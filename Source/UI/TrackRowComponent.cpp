#include "TrackRowComponent.h"

//==============================================================================
TrackRowComponent::TrackRowComponent (int idx)
    : trackIndex (idx), reelPlayhead (idx + 1)
{
    // ------------------------------------------------------------------
    // Group grip (drag the row onto another group)
    groupGrip.onGesture = [this] (GroupGrip::Phase ph, juce::Point<int> pos)
    {
        if (ph == GroupGrip::Phase::Click) { if (onContextMenu) onContextMenu(); }
        else if (onGripGesture) onGripGesture (ph, pos);
    };
    addAndMakeVisible (groupGrip);

    // Right-click anywhere on the row (also over the child widgets) opens the track menu.
    addMouseListener (this, true);

    // Reel playhead: shows track number, state colour, and sweep progress
    addAndMakeVisible (reelPlayhead);

    // ------------------------------------------------------------------
    // Waveform / loop track visualization
    addAndMakeVisible (loopTrack);

    // ------------------------------------------------------------------
    // Volume fader: vertical, range 0.0 - 2.0 (+6 dB), step 0.01, default 1.0.
    // Skewed so unity (loop plays back at the level it was recorded) sits at
    // 75% of the travel, leaving headroom above it. Double-click resets to unity.
    volumeSlider.setSliderStyle (juce::Slider::LinearVertical);
    volumeSlider.setRange (0.0, 2.0, 0.01);
    volumeSlider.setSkewFactor (std::log (0.75) / std::log (0.5));
    volumeSlider.setDoubleClickReturnValue (true, 1.0);
    volumeSlider.setValue (1.0, juce::dontSendNotification);
    volumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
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
    multiplierButton.setColour (juce::TextButton::textColourOffId, miggy::theme::fgSecondary);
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

    g.setColour (miggy::theme::bgLane.interpolatedWith (miggy::theme::bgLaneElevated, selectAlpha));
    g.fillAll();

    g.setColour (miggy::theme::lineHairline.interpolatedWith (miggy::theme::lineActiveGlow, selectAlpha));
    g.drawRect (bounds, selectAlpha > 0.5f ? 2 : 1);
}

void TrackRowComponent::paintOverChildren (juce::Graphics& g)
{
    if (dimAlpha > 0.001f)
    {
        g.setColour (miggy::theme::bgApp.withAlpha (0.45f * dimAlpha));
        g.fillRect (getLocalBounds().withTrimmedLeft (20));   // leave the grip fully visible
    }
    if (lifted)
    {
        g.setColour (miggy::theme::stateArmed.withAlpha (0.9f));
        g.drawRect (getLocalBounds(), 2);
    }
}

void TrackRowComponent::setGroupDimmed (bool dimmed)
{
    if (groupDimmed == dimmed)
        return;
    groupDimmed = dimmed;
    const float start = dimAlpha;
    const float target = dimmed ? 1.0f : 0.0f;
    dimAnimator = juce::ValueAnimatorBuilder{}
        .withEasing (juce::Easings::createEaseOut())
        .withDurationMs (200.0)
        .withValueChangedCallback ([this, start, target] (float t)
        {
            dimAlpha = start + (target - start) * t;
            repaint();
        })
        .build();
    dimAnimatorUpdater.addAnimator (dimAnimator);
    dimAnimator.start();
}

void TrackRowComponent::setLifted (bool shouldLift)
{
    if (lifted == shouldLift)
        return;
    lifted = shouldLift;
    repaint();
}

void TrackRowComponent::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() && onContextMenu)
        onContextMenu();
}

//==============================================================================
void TrackRowComponent::resized()
{
    auto bounds = getLocalBounds().reduced (2);
    const int h = bounds.getHeight();

    // Fluid sizing: reel/fader/toggle sizes scale with lane height (itself
    // fluid via MainComponent's FlexBox), clamped so they never shrink below
    // a stage-readability floor or grow past what looks proportionate.
    const int reelSize   = juce::jlimit (26, 44, h - 8);
    const int toggleSize = juce::jlimit (18, 26, h / 3);
    const int faderW     = juce::jlimit (14, 22, h / 4);
    const bool iconOnly  = bounds.getWidth() < 420; // fluid threshold, spec section 7

    juce::FlexBox fb;
    fb.flexDirection = juce::FlexBox::Direction::row;
    fb.alignItems = juce::FlexBox::AlignItems::center;
    fb.justifyContent = juce::FlexBox::JustifyContent::flexStart;

    fb.items.add (juce::FlexItem (groupGrip).withWidth (16.0f).withHeight ((float) h)
                      .withMargin (juce::FlexItem::Margin (0, 2, 0, 0)));
    fb.items.add (juce::FlexItem (reelPlayhead).withWidth ((float) reelSize).withHeight ((float) reelSize)
                      .withMargin (juce::FlexItem::Margin (0, 8, 0, 0)));

    fb.items.add (juce::FlexItem (loopTrack).withFlex (1.0f).withHeight ((float) h)
                      .withMargin (juce::FlexItem::Margin (0, 8, 0, 0)));

    fb.items.add (juce::FlexItem (volumeSlider).withWidth ((float) faderW).withHeight ((float) h)
                      .withMargin (juce::FlexItem::Margin (0, 6, 0, 0)));

    fb.items.add (juce::FlexItem (muteButton).withWidth ((float) toggleSize).withHeight ((float) toggleSize)
                      .withMargin (juce::FlexItem::Margin (0, 4, 0, 0)));
    fb.items.add (juce::FlexItem (soloButton).withWidth ((float) toggleSize).withHeight ((float) toggleSize));

    if (multiplierButton.isVisible())
    {
        const int multW = iconOnly ? 28 : 40;
        fb.items.add (juce::FlexItem (multiplierButton).withWidth ((float) multW).withHeight ((float) toggleSize)
                          .withMargin (juce::FlexItem::Margin (0, 0, 0, 4)));
    }

    fb.performLayout (bounds.toFloat());
}

//==============================================================================
void TrackRowComponent::setActive (bool active)
{
    if (active == isActive)
        return;

    isActive = active;
    const float start = selectAlpha;
    const float target = active ? 1.0f : 0.0f;

    selectGlideAnimator = juce::ValueAnimatorBuilder{}
        .withEasing (juce::Easings::createEaseOut())
        .withDurationMs (120.0)
        .withValueChangedCallback ([this, start, target] (float t)
        {
            selectAlpha = start + (target - start) * t;
            repaint();
        })
        .build();

    selectAnimatorUpdater.addAnimator (selectGlideAnimator);
    selectGlideAnimator.start();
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
    reelPlayhead.setState (state, progress);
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
