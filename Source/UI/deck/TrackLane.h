#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include <memory>
#include <vector>

#include "../../Audio/AudioState.h"
#include "../../Audio/LoopEngine.h"
#include "../../Audio/TrackState.h"
#include "../Theme.h"
#include "Motion.h"

namespace miggy::deck
{

/** One raw read of a track's audio-thread atomics. */
struct LaneSample
{
    LoopState state = LoopState::Empty;
    std::int64_t playbackPos = 0, loopLength = 0, recordPos = 0;
    double sampleRate = 48000.0;
};

//==============================================================================
/**
    TrackLane -- one 64 px track lane of the Play screen (design A).

    [number circle] [name / state label] [waveform with played portion + playhead] [multiplier] [M] [S]

    Everything is hand painted. Motion is driven ONLY by frame(): the owner (PlayView) calls it once per
    display refresh from a juce::VBlankAttachment. frame() reads the track's atomics, advances the
    animations and repaints just the dirty rectangle (the strip the playhead swept, or the circle/label
    while a colour is crossfading or the armed pulse runs). paint() allocates nothing: strings, fonts and
    the bar heights live in members, rebuilt only when their inputs change.

    Waveform = min/max bars from the loop's AudioThumbnail layers (the same data the old lane used).
    Message thread only.                                                                                  */
class TrackLane final : public juce::Component,
                        public juce::TooltipClient
{
public:
    explicit TrackLane (int trackIndex);
    ~TrackLane() override;

    int getTrackIndex() const noexcept { return trackIndex; }

    /** Where frame() reads its atomics from (null = leave the lane empty). */
    void attach (const TrackState* ts, const AudioState* as) noexcept { trackState = ts; audioState = as; }

    // ---- state pushed by MainComponent (same names the old TrackRowComponent had)
    void setActive (bool active);
    void setMuted (bool muted);
    void setSoloed (bool soloed);
    void setVolume (float vol);
    void setMultiplierVisible (bool editable);     ///< empty track + master loop exists: the multiplier is clickable
    void setMultiplier (int m);
    void setName (const juce::String& n);
    const juce::String& getName() const noexcept { return name; }
    /** Samples of the master loop (x this track's multiplier): the time span a NEW recording is drawn against. */
    void setReferenceLength (std::int64_t samples) noexcept { referenceLength = samples; }

    /** Set by the owning GroupBlock: 0.72 (idle group) .. 1 (live) and whether to print "group idle". */
    void setContentAlpha (float a);
    void setGroupIdle (bool idle);
    /** While being dragged the lane shows as a dim placeholder; the GroupsView draws the lifted copy. */
    void setDragPlaceholder (bool on);

    // ---- waveform data (delegates, same signatures as the old row)
    void startThumbnailRecording (double sampleRate);
    void feedThumbnail (const float* data, std::int64_t startSample, int numNewSamples);
    void rebuildLayerThumbnails (const std::vector<juce::AudioBuffer<float>>& layers, std::int64_t loopLen, double sampleRate);
    void flashClear();

    /** Display-refresh tick (seconds, monotonic). */
    void frame (double nowSec);

    // ---- callbacks (set by MainComponent / GroupsView)
    std::function<void()> onPress;                       ///< number circle pressed (record / play / overdub cycle)
    std::function<void()> onSelect;                      ///< lane clicked anywhere: make it the active track
    std::function<void()> onMuteToggled, onSoloToggled, onMultiplierClicked, onRename;
    std::function<void (juce::Point<int> screenPos)> onContextMenu;
    std::function<void (TrackLane&, const juce::MouseEvent&)> onDragBegin, onDragMove, onDragEnd;

    // ---- juce::Component / TooltipClient
    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    juce::String getTooltip() override;

    /** Moving states draw a playhead (test hook / GroupBlock). */
    LoopState getState() const noexcept { return state; }

private:
    enum class Hot { None, Circle, Name, Mute, Solo, Mult, Body };
    Hot hitTest (juce::Point<int> p) const;
    LaneSample readSample() const;
    void applyState (LoopState s, double nowSec);
    void rebuildBars (double nowSec);
    float peakAt (double t0, double t1) const;
    void repaintWave() { repaint (waveRect.getSmallestIntegerContainer()); }
    void repaintHead (float oldX, float newX);
    void setHot (Hot h);
    juce::Colour a (juce::Colour c) const { return c.withMultipliedAlpha (contentAlpha * placeholderAlpha); }
    static const char* labelFor (LoopState s);
    static bool isMoving (LoopState s) noexcept
    {
        return s == LoopState::Playing || s == LoopState::Overdubbing || s == LoopState::Recording;
    }

    const int trackIndex;
    const TrackState* trackState = nullptr;
    const AudioState* audioState = nullptr;

    // model
    LoopState state = LoopState::Empty;
    juce::String name, stateLabel;
    bool active = false, muted = false, soloed = false, multEditable = false, groupIdle = false;
    int multiplier = 1;
    float volume = 1.0f;
    float contentAlpha = 1.0f, placeholderAlpha = 1.0f;
    std::int64_t referenceLength = 0;

    // animation
    AnimatedValue colourMix { 1.0f };      ///< 0 -> prevColour, 1 -> current state colour
    AnimatedValue activeMix { 0.0f };      ///< active-track ring
    AnimatedValue flashMix { 0.0f };       ///< clear flash
    AnimatedValue fillMix { 0.0f };        ///< number circle fill (moving states)
    bool liveFeed = false;                 ///< thumbnails are being fed (recording / overdub)
    juce::String numText, multText;
    juce::Colour prevColour, curColour;
    PositionInterpolator interp;
    float headX = -1.0f;                   ///< playhead x in lane coordinates, < 0 = hidden
    double headFrac = 0.0;                 ///< 0..1 along the waveform
    double lastBarBuild = 0.0;
    bool barsDirty = true;
    float pulseNow = 1.0f;                 ///< armed pulse 0.55..1

    // waveform (thumbnail layers -> bars)
    std::vector<std::unique_ptr<juce::AudioThumbnail>> layers;
    double thumbSampleRate = 48000.0;
    std::int64_t thumbLoopLength = 0;
    std::vector<float> bars;               ///< 0.18..1 normalised heights, one per drawn bar
    std::vector<float> placeholder;        ///< decorative bars for empty / armed lanes
    float runningMax = 0.02f;
    double barsViewSec = 0.0;

    // geometry (lane coordinates)
    juce::Rectangle<float> circleRect, nameRect, labelRect, waveRect, multRect, muteRect, soloRect;
    float barPitch = 10.0f, barWidth = 8.0f;
    int numBars = 0;

    // interaction
    Hot hot = Hot::None, pressed = Hot::None;
    bool dragging = false;

    // fonts (built once)
    juce::Font nameFont, labelFont, numFont, multFont, msFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackLane)
};

} // namespace miggy::deck
