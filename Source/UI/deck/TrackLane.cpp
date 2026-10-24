#include "TrackLane.h"
#include "Fonts.h"
#include "Perf.h"

namespace miggy::deck
{

namespace th = miggy::theme;

namespace
{
    constexpr float kBarGap = 2.0f;
    constexpr float kTargetPitch = 10.0f;     // ~64 bars at the mockup's lane width
    constexpr double kBarRefreshSec = 1.0 / 15.0;

    juce::AudioFormatManager& sharedFormats()
    {
        static juce::AudioFormatManager fm;
        static bool init = (fm.registerBasicFormats(), true);
        juce::ignoreUnused (init);
        return fm;
    }

    juce::AudioThumbnailCache& sharedCache()
    {
        static juce::AudioThumbnailCache c { 8 };
        return c;
    }

    // Deterministic decorative bars used by empty / armed lanes (same formula as the mockup's waveFor()).
    float decorativeBar (int seed, float index)
    {
        const float v = std::abs (std::sin ((float) seed * 12.9898f + index * 0.73f) * std::cos (index * 0.31f + (float) seed));
        return 0.18f + v * 0.82f;
    }
}

//==============================================================================
TrackLane::TrackLane (int idx)
    : trackIndex (idx),
      nameFont (Fonts::make (Face::Barlow, 16.0f, 600)),
      labelFont (Fonts::make (Face::Barlow, 11.0f, 600, 1.2f)),
      numFont (Fonts::make (Face::JetBrainsMono, 18.0f, 700)),
      multFont (Fonts::make (Face::JetBrainsMono, 13.0f, 500)),
      msFont (Fonts::make (Face::Barlow, 12.0f, 600))
{
    name = "Track " + juce::String (idx + 1);
    numText = juce::String (idx + 1);
    multText = juce::String (juce::CharPointer_UTF8 ("1\xC3\x97"));
    curColour = prevColour = th::stateColour (LoopState::Empty);
    stateLabel = labelFor (LoopState::Empty);
    setOpaque (false);
    setRepaintsOnMouseActivity (false);
}

TrackLane::~TrackLane() = default;

//==============================================================================
const char* TrackLane::labelFor (LoopState s)
{
    switch (s)
    {
        case LoopState::Empty:       return "EMPTY";
        case LoopState::Recording:   return "RECORDING";
        case LoopState::Playing:     return "PLAYING";
        case LoopState::Overdubbing: return "OVERDUB";
        case LoopState::Stopped:     return "STOPPED";
        case LoopState::Armed:       return "WAITING FOR BAR 1";
    }
    return "";
}

void TrackLane::setActive (bool a_)
{
    if (active == a_)
        return;
    active = a_;
    activeMix.setTarget (a_ ? 1.0f : 0.0f, FrameClock::now(), 0.15);
}

void TrackLane::setMuted (bool m)   { if (muted != m)   { muted = m;   repaint (muteRect.getSmallestIntegerContainer()); } }
void TrackLane::setSoloed (bool s)  { if (soloed != s)  { soloed = s;  repaint (soloRect.getSmallestIntegerContainer()); } }
void TrackLane::setVolume (float v) { volume = v; }

void TrackLane::setMultiplierVisible (bool editable)
{
    if (multEditable == editable)
        return;
    multEditable = editable;
    repaint (multRect.getSmallestIntegerContainer());
}

void TrackLane::setMultiplier (int m)
{
    if (multiplier == m)
        return;
    multiplier = m;
    multText = juce::String (m) + juce::String (juce::CharPointer_UTF8 ("\xC3\x97"));
    repaint (multRect.getSmallestIntegerContainer());
}

void TrackLane::setName (const juce::String& n)
{
    if (n == name)
        return;
    name = n;
    repaint (nameRect.getSmallestIntegerContainer());
}

void TrackLane::setContentAlpha (float v)
{
    if (std::abs (v - contentAlpha) < 0.002f)
        return;
    contentAlpha = v;
    repaint();
}

void TrackLane::setGroupIdle (bool idle)
{
    if (groupIdle == idle)
        return;
    groupIdle = idle;
    stateLabel = juce::String (labelFor (state)) + (idle && state != LoopState::Empty ? juce::String (juce::CharPointer_UTF8 (" \xC2\xB7 group idle")) : juce::String());
    repaint();
}

void TrackLane::setDragPlaceholder (bool on)
{
    const float v = on ? 0.35f : 1.0f;
    if (placeholderAlpha == v)
        return;
    placeholderAlpha = v;
    repaint();
}

//==============================================================================
void TrackLane::startThumbnailRecording (double sampleRate)
{
    layers.clear();
    layers.push_back (std::make_unique<juce::AudioThumbnail> (512, sharedFormats(), sharedCache()));
    layers[0]->reset (1, sampleRate, (juce::int64) (sampleRate * 60.0 * 5.0));
    thumbSampleRate = sampleRate;
    thumbLoopLength = 0;
    runningMax = 0.02f;
    liveFeed = true;
    barsDirty = true;
}

void TrackLane::feedThumbnail (const float* data, std::int64_t startSample, int numNewSamples)
{
    if (layers.empty())
        return;
    // AudioThumbnail::addBlock only reads the data; the const_cast is for its non-const signature.
    float* mutableData = const_cast<float*> (data);
    juce::AudioBuffer<float> view (&mutableData, 1, numNewSamples);
    layers[0]->addBlock (startSample, view, 0, numNewSamples);
    liveFeed = true;
    barsDirty = true;
}

void TrackLane::rebuildLayerThumbnails (const std::vector<juce::AudioBuffer<float>>& layerBuffers,
                                        std::int64_t loopLen, double sampleRate)
{
    layers.clear();
    for (const auto& buf : layerBuffers)
    {
        auto t = std::make_unique<juce::AudioThumbnail> (512, sharedFormats(), sharedCache());
        t->reset (1, sampleRate, loopLen);
        float* data = const_cast<float*> (buf.getReadPointer (0));
        juce::AudioBuffer<float> view (&data, 1, (int) loopLen);
        t->addBlock (0, view, 0, (int) loopLen);
        layers.push_back (std::move (t));
    }
    thumbSampleRate = sampleRate;
    thumbLoopLength = loopLen;
    runningMax = 0.02f;
    liveFeed = false;
    barsDirty = true;
}

void TrackLane::flashClear()
{
    layers.clear();
    thumbLoopLength = 0;
    runningMax = 0.02f;
    liveFeed = false;
    bars.assign (bars.size(), 0.18f);
    flashMix.snap (1.0f);
    flashMix.setTarget (0.0f, FrameClock::now(), 0.25);
    barsDirty = true;
    repaintWave();
}

//==============================================================================
float TrackLane::peakAt (double t0, double t1) const
{
    float peak = 0.0f;
    for (auto& l : layers)
    {
        float mn = 0.0f, mx = 0.0f;
        l->getApproximateMinMax (t0, t1, 0, mn, mx);
        peak = juce::jmax (peak, std::abs (mn), std::abs (mx));
    }
    return peak;
}

void TrackLane::rebuildBars (double nowSec)
{
    lastBarBuild = nowSec;
    barsDirty = false;
    if (numBars <= 0)
        return;
    if ((int) bars.size() != numBars)
        bars.assign ((size_t) numBars, 0.18f);

    if (layers.empty() || state == LoopState::Empty || state == LoopState::Armed)
        return;

    double viewSec = barsViewSec;
    if (state != LoopState::Recording)
        viewSec = thumbSampleRate > 0.0 ? (double) thumbLoopLength / thumbSampleRate : 0.0;
    if (viewSec <= 0.0)
        return;

    const double step = viewSec / (double) numBars;
    float maxPeak = 0.0f;
    for (int i = 0; i < numBars; ++i)
    {
        const float p = peakAt ((double) i * step, (double) (i + 1) * step);
        bars[(size_t) i] = p;
        maxPeak = juce::jmax (maxPeak, p);
    }
    runningMax = juce::jmax (runningMax, maxPeak);
    const float inv = 1.0f / runningMax;
    for (auto& b : bars)
        b = 0.18f + 0.82f * std::pow (juce::jmin (1.0f, b * inv), 0.8f);
}

//==============================================================================
LaneSample TrackLane::readSample() const
{
    LaneSample s;
    if (trackState == nullptr)
        return s;
    s.state = static_cast<LoopState> (trackState->loopState.load (std::memory_order_acquire));
    s.playbackPos = trackState->playbackPos.load (std::memory_order_relaxed);
    s.loopLength = trackState->loopLength.load (std::memory_order_relaxed);
    s.recordPos = trackState->recordPos.load (std::memory_order_relaxed);
    if (audioState != nullptr)
        s.sampleRate = audioState->currentSampleRate.load (std::memory_order_relaxed);
    return s;
}

void TrackLane::applyState (LoopState s, double nowSec)
{
    // Crossfade from whatever colour is currently on screen.
    prevColour = prevColour.interpolatedWith (curColour, colourMix.value());
    curColour = th::stateColour (s);
    colourMix.snap (0.0f);
    colourMix.setTarget (1.0f, nowSec, 0.15);
    fillMix.setTarget (isMoving (s) ? 1.0f : 0.0f, nowSec, 0.15);

    state = s;
    stateLabel = juce::String (labelFor (s)) + (groupIdle && s != LoopState::Empty ? juce::String (juce::CharPointer_UTF8 (" \xC2\xB7 group idle")) : juce::String());
    interp.reset();
    barsDirty = true;
    if (s != LoopState::Recording && s != LoopState::Overdubbing)
        liveFeed = false;
    repaint();
}

void TrackLane::repaintHead (float oldX, float newX)
{
    const auto wave = waveRect.getSmallestIntegerContainer();
    if (oldX < 0.0f || std::abs (newX - oldX) > waveRect.getWidth() * 0.5f)
    {
        repaint (wave);
        return;
    }
    if (std::abs (newX - oldX) < 0.02f)
        return;
    const float x0 = juce::jmin (oldX, newX) - barPitch - 2.0f;
    const float x1 = juce::jmax (oldX, newX) + barPitch + 2.0f;
    repaint (juce::Rectangle<float> (x0, waveRect.getY(), x1 - x0, waveRect.getHeight())
                 .getSmallestIntegerContainer().getIntersection (wave));
}

void TrackLane::frame (double now)
{
    if (! isShowing())
        return;

    const LaneSample s = readSample();
    if (s.state != state)
        applyState (s.state, now);

    // ---- animations
    const bool colourMoved = colourMix.update (now);
    const bool fillMoved = fillMix.update (now);
    const bool activeMoved = activeMix.update (now);
    const bool flashMoved = flashMix.update (now);
    const bool armed = state == LoopState::Armed;
    const float pulse = armed ? 0.55f + 0.45f * pulse01 (now, 1.3) : 1.0f;
    const bool pulseMoved = armed || pulse != pulseNow;
    pulseNow = pulse;

    if (colourMoved || fillMoved || activeMoved || pulseMoved)
    {
        repaint (circleRect.expanded (7.0f).getSmallestIntegerContainer());
        repaint (0, (int) circleRect.getY() - 8, 10, (int) circleRect.getHeight() + 16);
        repaint (labelRect.getSmallestIntegerContainer());
    }
    if (colourMoved || flashMoved)
        repaintWave();

    // ---- position / playhead
    if (isMoving (state) && waveRect.getWidth() > 20.0f)
    {
        const bool rec = state == LoopState::Recording;
        const std::int64_t observed = rec ? s.recordPos : s.playbackPos;
        const std::int64_t len = rec ? 0 : s.loopLength;
        const double phase = interp.update (observed, len, s.sampleRate, now, true);

        double frac = 0.0;
        if (rec)
        {
            const double view = juce::jmax ((double) referenceLength, phase, s.sampleRate * 0.5);
            frac = phase / view;
            barsViewSec = view / s.sampleRate;
        }
        else if (len > 0)
            frac = phase / (double) len;

        headFrac = juce::jlimit (0.0, 1.0, frac);
        const float newX = waveRect.getX() + 8.0f + (float) headFrac * (waveRect.getWidth() - 16.0f);
        repaintHead (headX, newX);
        headX = newX;
    }
    else if (headX >= 0.0f)
    {
        headX = -1.0f;
        interp.reset();
        repaintWave();
    }

    // ---- waveform bars (throttled while live-feeding)
    if (barsDirty && (! liveFeed || now - lastBarBuild >= kBarRefreshSec))
    {
        rebuildBars (now);
        repaintWave();
    }
}

//==============================================================================
void TrackLane::resized()
{
    const float w = (float) getWidth(), h = (float) getHeight();
    const float circle = juce::jmin (44.0f, h - 12.0f);
    circleRect = { 16.0f, (h - circle) * 0.5f, circle, circle };

    const float nameX = circleRect.getRight() + 16.0f;
    const float nameW = w < 760.0f ? 112.0f : 150.0f;
    const float nameH = 19.0f, labelH = 13.0f, stack = nameH + 3.0f + labelH;
    nameRect = { nameX, (h - stack) * 0.5f, nameW, nameH };
    labelRect = { nameX, nameRect.getBottom() + 3.0f, nameW, labelH };

    const float btn = juce::jmin (34.0f, h - 14.0f);
    soloRect = { w - 16.0f - btn, (h - btn) * 0.5f, btn, btn };
    muteRect = { soloRect.getX() - 6.0f - btn, soloRect.getY(), btn, btn };
    multRect = { muteRect.getX() - 16.0f - 40.0f, (h - 18.0f) * 0.5f, 40.0f, 18.0f };

    const float waveX = nameRect.getRight() + 16.0f;
    const float waveH = juce::jmin (44.0f, h - 20.0f);
    waveRect = { waveX, (h - waveH) * 0.5f, juce::jmax (10.0f, multRect.getX() - 16.0f - waveX), waveH };

    const float inner = waveRect.getWidth() - 16.0f;
    numBars = juce::jmax (8, (int) std::floor ((inner + kBarGap) / kTargetPitch));
    barPitch = (inner + kBarGap) / (float) numBars;
    barWidth = barPitch - kBarGap;

    placeholder.resize ((size_t) numBars);
    for (int i = 0; i < numBars; ++i)
        placeholder[(size_t) i] = decorativeBar (trackIndex + 1, (float) i * 64.0f / (float) numBars);
    barsDirty = true;
    headX = -1.0f;
}

//==============================================================================
void TrackLane::paint (juce::Graphics& g)
{
    Perf::Scope perf (Perf::paintUs, Perf::paintMaxUs, Perf::paints);
    const auto clip = g.getClipBounds().toFloat();
    const juce::Colour cs = prevColour.interpolatedWith (curColour, colourMix.value());
    const bool moving = isMoving (state);
    const float fill = fillMix.value();
    const float pulse = pulseNow;

    // ---- selected-track accent (left edge) + number circle
    if (activeMix.value() > 0.01f && clip.getX() < 10.0f)
    {
        g.setColour (a (th::statePlay.withAlpha (0.85f * activeMix.value())));
        g.fillRoundedRectangle (3.0f, (float) getHeight() * 0.2f, 3.0f, (float) getHeight() * 0.6f, 1.5f);
    }
    if (clip.intersects (circleRect.expanded (7.0f)))
    {
        if (activeMix.value() > 0.01f)
        {
            g.setColour (a (cs.withAlpha (0.7f * activeMix.value())));
            g.drawEllipse (circleRect.expanded (4.5f), 1.5f);
        }
        const bool hotC = hot == Hot::Circle;
        const float f = juce::jmax (fill, pressed == Hot::Circle ? 0.55f : (hotC ? 0.18f : 0.0f));
        if (f > 0.0f)
        {
            g.setColour (a (cs.withAlpha (f * pulse)));
            g.fillEllipse (circleRect);
        }
        g.setColour (a (cs.withAlpha (pulse)));
        g.drawEllipse (circleRect.reduced (1.0f), 2.0f);
        g.setColour (a (cs.interpolatedWith (th::bgApp, fill).withAlpha (pulse)));
        g.setFont (numFont);
        g.drawText (numText, circleRect.toNearestInt(), juce::Justification::centred, false);
    }

    // ---- name + state label
    if (clip.intersects (nameRect.getUnion (labelRect)))
    {
        g.setColour (a (hot == Hot::Name ? th::fgPrimary.brighter (0.2f) : th::fgPrimary));
        g.setFont (nameFont);
        g.drawText (name, nameRect, juce::Justification::centredLeft, true);
        g.setColour (a (cs.withAlpha (pulse)));
        g.setFont (labelFont);
        g.drawText (stateLabel, labelRect, juce::Justification::centredLeft, true);
    }

    // ---- waveform
    if (clip.intersects (waveRect))
    {
        g.setColour (a (th::bgLane));
        g.fillRoundedRectangle (waveRect, 6.0f);

        const bool decorative = state == LoopState::Empty || state == LoopState::Armed || layers.empty();
        const auto& hs = decorative ? placeholder : bars;
        const float heightScale = state == LoopState::Empty ? 0.2f : 1.0f;
        const float mid = waveRect.getCentreY();
        const float area = waveRect.getHeight();
        const juce::Colour idleCol = groupIdle ? th::waveIdleDim : th::waveIdle;
        const float x0 = waveRect.getX() + 8.0f;
        const int n = (int) juce::jmin ((size_t) numBars, hs.size());

        for (int i = 0; i < n; ++i)
        {
            const float x = x0 + (float) i * barPitch;
            if (x + barWidth < clip.getX() - 1.0f)
                continue;
            if (x > clip.getRight() + 1.0f)
                break;

            juce::Colour col;
            if (state == LoopState::Empty)
                col = th::lineHairline;
            else if (state == LoopState::Armed)
                col = th::waveArmed;
            else
            {
                const double startFrac = (double) i / (double) numBars;
                if (moving && startFrac < headFrac)
                    col = cs;
                else if (state == LoopState::Recording)
                    col = th::waveNotYet;
                else
                    col = idleCol;
            }
            const float bh = juce::jmax (2.0f, hs[(size_t) i] * heightScale * area);
            g.setColour (a (col));
            g.fillRoundedRectangle (x, mid - bh * 0.5f, barWidth, bh, 1.0f);
        }

        if (moving && headX >= 0.0f)
        {
            g.setColour (a (th::playhead));
            g.fillRect (headX - 1.0f, waveRect.getY() + 4.0f, 2.0f, area - 8.0f);
        }
        if (flashMix.value() > 0.01f)
        {
            g.setColour (th::playhead.withAlpha (0.35f * flashMix.value()));
            g.fillRoundedRectangle (waveRect, 6.0f);
        }
    }

    // ---- multiplier
    if (clip.intersects (multRect) && (state != LoopState::Empty || multEditable))
    {
        const bool clickable = multEditable && state == LoopState::Empty;
        g.setColour (a (clickable ? (hot == Hot::Mult ? th::fgPrimary : th::fgTertiary) : th::fgSecondary));
        g.setFont (multFont);
        g.drawText (multText, multRect.toNearestInt(), juce::Justification::centredRight, false);
    }

    // ---- M / S
    auto drawToggle = [&] (juce::Rectangle<float> r, const char* text, bool on, juce::Colour onCol, bool isHot)
    {
        if (! clip.intersects (r))
            return;
        auto rr = r.reduced (0.5f);
        if (on)
        {
            g.setColour (a (onCol.withAlpha (0.18f)));
            g.fillRoundedRectangle (rr, 6.0f);
        }
        else if (isHot)
        {
            g.setColour (a (th::bgBlock));
            g.fillRoundedRectangle (rr, 6.0f);
        }
        g.setColour (a (on ? onCol : (isHot ? th::lineBorder.brighter (0.35f) : th::lineBorder)));
        g.drawRoundedRectangle (rr, 6.0f, 1.0f);
        g.setColour (a (on ? onCol : (isHot ? th::fgPrimary : th::fgSecondary)));
        g.setFont (msFont);
        g.drawText (text, r.toNearestInt(), juce::Justification::centred, false);
    };
    drawToggle (muteRect, "M", muted, th::stateOverdub, hot == Hot::Mute);
    drawToggle (soloRect, "S", soloed, th::stateArmed, hot == Hot::Solo);
}

//==============================================================================
TrackLane::Hot TrackLane::hitTest (juce::Point<int> pt) const
{
    const auto p = pt.toFloat();
    if (circleRect.contains (p)) return Hot::Circle;
    if (muteRect.contains (p))   return Hot::Mute;
    if (soloRect.contains (p))   return Hot::Solo;
    if (multEditable && state == LoopState::Empty && multRect.contains (p)) return Hot::Mult;
    if (nameRect.getUnion (labelRect).contains (p)) return Hot::Name;
    return Hot::Body;
}

void TrackLane::setHot (Hot h)
{
    if (hot == h)
        return;
    const auto old = hot;
    hot = h;
    auto rectFor = [this] (Hot x) -> juce::Rectangle<float>
    {
        switch (x)
        {
            case Hot::Circle: return circleRect.expanded (2.0f);
            case Hot::Mute:   return muteRect;
            case Hot::Solo:   return soloRect;
            case Hot::Mult:   return multRect;
            case Hot::Name:   return nameRect;
            default:          return {};
        }
    };
    repaint (rectFor (old).getSmallestIntegerContainer());
    repaint (rectFor (h).getSmallestIntegerContainer());
    const bool clickable = h == Hot::Circle || h == Hot::Mute || h == Hot::Solo || h == Hot::Mult;
    setMouseCursor (clickable ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void TrackLane::mouseMove (const juce::MouseEvent& e) { setHot (hitTest (e.getPosition())); }
void TrackLane::mouseExit (const juce::MouseEvent&)   { setHot (Hot::None); }

void TrackLane::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        if (onContextMenu)
            onContextMenu (e.getScreenPosition());
        pressed = Hot::None;
        return;
    }

    pressed = hitTest (e.getPosition());
    dragging = false;
    if (onSelect)
        onSelect();
    if (pressed == Hot::Circle)
    {
        repaint (circleRect.expanded (2.0f).getSmallestIntegerContainer());
        if (onPress)
            onPress();       // act on press, like the footswitch
    }
}

void TrackLane::mouseDrag (const juce::MouseEvent& e)
{
    if (pressed != Hot::Body && pressed != Hot::Name)
        return;
    if (! dragging)
    {
        if (e.getDistanceFromDragStart() < 6)
            return;
        dragging = true;
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        if (onDragBegin)
            onDragBegin (*this, e);
    }
    if (onDragMove)
        onDragMove (*this, e);
}

void TrackLane::mouseUp (const juce::MouseEvent& e)
{
    const auto was = pressed;
    pressed = Hot::None;
    if (dragging)
    {
        dragging = false;
        setMouseCursor (juce::MouseCursor::NormalCursor);
        if (onDragEnd)
            onDragEnd (*this, e);
        return;
    }
    if (was == Hot::Circle)
        repaint (circleRect.expanded (2.0f).getSmallestIntegerContainer());
    if (e.mods.isPopupMenu() || was == Hot::None || hitTest (e.getPosition()) != was)
        return;
    switch (was)
    {
        case Hot::Mute: if (onMuteToggled) onMuteToggled(); break;
        case Hot::Solo: if (onSoloToggled) onSoloToggled(); break;
        case Hot::Mult: if (onMultiplierClicked) onMultiplierClicked(); break;
        default: break;
    }
}

void TrackLane::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (hitTest (e.getPosition()) == Hot::Name && onRename)
        onRename();
}

juce::String TrackLane::getTooltip()
{
    switch (hot)
    {
        case Hot::Circle:
            switch (state)
            {
                case LoopState::Empty:       return "Record";
                case LoopState::Armed:       return "Cancel the queued recording";
                case LoopState::Recording:   return "Close the loop and play";
                case LoopState::Playing:     return "Overdub";
                case LoopState::Overdubbing: return "Stop overdubbing, keep playing";
                case LoopState::Stopped:     return "Play";
            }
            return {};
        case Hot::Mute: return muted ? "Unmute track" : "Mute track";
        case Hot::Solo: return soloed ? "Unsolo track" : "Solo track";
        case Hot::Mult: return "Loop length multiplier (click to change)";
        case Hot::Name: return "Double-click to rename";
        case Hot::Body: return "Drag onto another block to move this track - right-click for more";
        default: return {};
    }
}

} // namespace miggy::deck
