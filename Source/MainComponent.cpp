#include "MainComponent.h"

//==============================================================================
MainComponent::MainComponent()
{
    // Initialise the audio engine -- restores saved device state, starts callback
    audioEngine.initialise();

    // ------------------------------------------------------------------
    // Title label
    titleLabel.setText ("Miggy Loops", juce::dontSendNotification);
    titleLabel.setColour (juce::Label::textColourId, juce::Colours::white);
    titleLabel.setFont (juce::FontOptions (36.0f, juce::Font::bold));
    titleLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (titleLabel);

    // ------------------------------------------------------------------
    // Device selectors (input + output)
    deviceSelector.setDeviceManager (&audioEngine.getDeviceManager());
    addAndMakeVisible (deviceSelector);

    // Buffer size selector
    bufferSizeSelector.setDeviceManager (&audioEngine.getDeviceManager());
    addAndMakeVisible (bufferSizeSelector);

    // ------------------------------------------------------------------
    // Gain knobs -- constructed here so AudioState atomics are already valid
    inputGainKnob   = std::make_unique<GainKnob> ("Input Gain",
                                                   &audioEngine.getAudioState().inputGain);
    monitorVolumeKnob = std::make_unique<GainKnob> ("Monitor",
                                                     &audioEngine.getAudioState().monitorGain);
    addAndMakeVisible (*inputGainKnob);
    addAndMakeVisible (*monitorVolumeKnob);

    // ------------------------------------------------------------------
    // Input meter
    addAndMakeVisible (inputMeter);

    // Latency display
    addAndMakeVisible (latencyDisplay);
    addAndMakeVisible (measureLatencyButton);

    // Glitch indicator
    addAndMakeVisible (glitchIndicator);

    // ------------------------------------------------------------------
    // "No device" message label
    noDeviceLabel.setText ("Connect an audio interface to get started",
                           juce::dontSendNotification);
    noDeviceLabel.setColour (juce::Label::textColourId, juce::Colour (0xffff8f00));  // amber
    noDeviceLabel.setFont (juce::FontOptions (18.0f, juce::Font::bold));
    noDeviceLabel.setJustificationType (juce::Justification::centred);
    noDeviceLabel.setVisible (false);
    addAndMakeVisible (noDeviceLabel);

    sampleRateNoticeLabel.setText ("", juce::dontSendNotification);
    sampleRateNoticeLabel.setColour (juce::Label::backgroundColourId,
                                     juce::Colour (0xdd2b2d42));
    sampleRateNoticeLabel.setColour (juce::Label::textColourId,
                                     juce::Colour (0xffffc857));
    sampleRateNoticeLabel.setFont (juce::FontOptions (15.0f, juce::Font::bold));
    sampleRateNoticeLabel.setJustificationType (juce::Justification::centred);
    sampleRateNoticeLabel.setVisible (false);
    addAndMakeVisible (sampleRateNoticeLabel);

    // ------------------------------------------------------------------
    // Phase 3 Plan 02: 4-track row components
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        trackRows[t] = std::make_unique<TrackRowComponent> (t);

        // Volume callback: write to TrackState atomic
        trackRows[t]->onVolumeChanged = [this, t] (float v)
        {
            audioEngine.getTrackState (t).volume.store (v, std::memory_order_relaxed);
        };

        // Mute toggle callback: flip muted flag, update button visual
        trackRows[t]->onMuteToggled = [this, t]()
        {
            auto& ts = audioEngine.getTrackState (t);
            bool wasMuted = ts.muted.load (std::memory_order_relaxed);
            ts.muted.store (!wasMuted, std::memory_order_relaxed);
            trackRows[t]->setMuted (!wasMuted);
        };

        // Solo toggle callback: flip soloed flag, update button visual
        trackRows[t]->onSoloToggled = [this, t]()
        {
            auto& ts = audioEngine.getTrackState (t);
            bool wasSoloed = ts.soloed.load (std::memory_order_relaxed);
            ts.soloed.store (!wasSoloed, std::memory_order_relaxed);
            trackRows[t]->setSoloed (!wasSoloed);
        };

        // Multiplier callback: store per-track multiplier
        trackRows[t]->onMultiplierChanged = [this, t] (int m)
        {
            trackMultiplier[t] = m;
        };

        addAndMakeVisible (*trackRows[t]);
    }

    // ------------------------------------------------------------------
    // Main control button -- R key events routed via addKeyListener
    mainButton = std::make_unique<MainButton>();

    mainButton->onSingleTap  = [this]() { handleMainButtonTap(); };

    addAndMakeVisible (*mainButton);

    // Required for keyStateChanged to reach MainButton via addKeyListener
    setWantsKeyboardFocus (true);
    // Route key events to MainButton (gesture detection) and this component (number keys, Cmd+Z, etc.)
    addKeyListener (mainButton.get());
    addKeyListener (this);

    // ------------------------------------------------------------------
    // Control buttons: style and wire callbacks
    auto styleButton = [] (juce::TextButton& btn)
    {
        btn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2a2a3e));
        btn.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        btn.setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    };

    styleButton (clearButton);
    styleButton (undoButton);
    styleButton (redoButton);
    styleButton (stopButton);
    styleButton (measureLatencyButton);

    addAndMakeVisible (clearButton);
    addAndMakeVisible (undoButton);
    addAndMakeVisible (redoButton);
    addAndMakeVisible (stopButton);

    clearButton.onClick = [this]() { clearActiveTrack(); };

    undoButton.onClick = [this]()
    {
        audioEngine.getLoopEngine (activeTrack).undoOverdub();
        rebuildLayerThumbnails (activeTrack);
    };

    redoButton.onClick = [this]()
    {
        audioEngine.getLoopEngine (activeTrack).redoOverdub();
        rebuildLayerThumbnails (activeTrack);
    };

    stopButton.onClick = [this]()
    {
        audioEngine.getLoopEngine (activeTrack).stop();
    };

    measureLatencyButton.onClick = [this]()
    {
        auto& audioState = audioEngine.getAudioState();
        audioState.measuredLatencySamples.store (-1, std::memory_order_relaxed);
        audioState.latencyMeasureStatus.store (
            static_cast<int> (LatencyMeasureStatus::Measuring), std::memory_order_relaxed);
        audioState.latencyMeasureRequested.store (true, std::memory_order_relaxed);
    };

    // Initial button states
    undoButton.setEnabled (false);
    redoButton.setEnabled (false);
    clearButton.setEnabled (false);
    stopButton.setEnabled (false);

    // ------------------------------------------------------------------
    // Initialize active track and visibility
    setActiveTrack (0);
    updateTrackVisibility();

    // ------------------------------------------------------------------
    // Poll audio state at 60 fps for smooth UI updates
    startTimerHz (60);

    // Set size LAST -- triggers resized() which requires all components to exist
    setSize (800, 820);
}

MainComponent::~MainComponent()
{
    stopTimer();
    removeKeyListener (mainButton.get());
    removeKeyListener (this);
    audioEngine.shutdown();
}

//==============================================================================
void MainComponent::handleMainButtonTap()
{
    auto& le = audioEngine.getLoopEngine (activeTrack);
    auto state = le.getState();

    if (state == LoopState::Empty)
    {
        // Always free-length recording -- quantization happens on stop
        le.startRecording();
        trackRows[activeTrack]->startThumbnailRecording (
            audioEngine.getAudioState().currentSampleRate.load());
        lastThumbnailFeedPos[activeTrack] = 0;
    }
    else if (state == LoopState::Recording)
    {
        if (masterLoopLength == 0)
        {
            // First track defines master loop length
            le.stopRecordingAndPlay();
            masterLoopLength = le.getLoopLengthSamples();
        }
        else
        {
            // Subsequent tracks snap to nearest multiple of master length (1x-8x)
            le.stopRecordingQuantized (masterLoopLength, 8);
        }
        rebuildLayerThumbnails (activeTrack);
        updateTrackVisibility();
    }
    else if (state == LoopState::Playing)
    {
        le.startOverdub();
    }
    else if (state == LoopState::Overdubbing)
    {
        le.stopOverdub();
        rebuildLayerThumbnails (activeTrack);
    }
    else if (state == LoopState::Stopped)
    {
        le.resume();
    }
}

//==============================================================================
bool MainComponent::keyPressed (const juce::KeyPress& key, juce::Component* /*originatingComponent*/)
{
    // Number keys 1-4: select active track (MUST consume before other handlers)
    const int kc = key.getKeyCode();
    if (kc >= '1' && kc <= '4')
    {
        setActiveTrack (kc - '1');
        return true;
    }

    // Up/Down arrows: select track
    if (kc == juce::KeyPress::upKey)
    {
        if (activeTrack > 0)
            setActiveTrack (activeTrack - 1);
        return true;
    }
    if (kc == juce::KeyPress::downKey)
    {
        if (activeTrack < NUM_TRACKS - 1)
            setActiveTrack (activeTrack + 1);
        return true;
    }

    // Left/Right arrows: adjust active track volume
    if (kc == juce::KeyPress::leftKey || kc == juce::KeyPress::rightKey)
    {
        auto& ts = audioEngine.getTrackState (activeTrack);
        float vol = ts.volume.load (std::memory_order_relaxed);
        float step = 0.05f;
        if (kc == juce::KeyPress::leftKey)
            vol = std::max (0.0f, vol - step);
        else
            vol = std::min (1.5f, vol + step);
        ts.volume.store (vol, std::memory_order_relaxed);
        trackRows[activeTrack]->setVolume (vol);
        return true;
    }

    // Cmd+Shift+Z = redo on active track
    if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown()
        && key.getKeyCode() == 'Z')
    {
        audioEngine.getLoopEngine (activeTrack).redoOverdub();
        rebuildLayerThumbnails (activeTrack);
        return true;
    }

    // Cmd+Z = undo on active track
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'Z')
    {
        audioEngine.getLoopEngine (activeTrack).undoOverdub();
        rebuildLayerThumbnails (activeTrack);
        return true;
    }

    // Cmd+Shift+Backspace = clear all tracks
    if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown()
        && key.getKeyCode() == juce::KeyPress::backspaceKey)
    {
        clearAllTracks();
        return true;
    }

    // Delete/Backspace = clear active track
    if (key.getKeyCode() == juce::KeyPress::deleteKey
        || key.getKeyCode() == juce::KeyPress::backspaceKey)
    {
        clearActiveTrack();
        return true;
    }

    // Spacebar = master transport (stop ALL playing/overdubbing, or resume ALL stopped)
    if (key.getKeyCode() == juce::KeyPress::spaceKey)
    {
        for (int t = 0; t < NUM_TRACKS; ++t)
        {
            auto& le = audioEngine.getLoopEngine (t);
            auto state = le.getState();
            if (state == LoopState::Playing || state == LoopState::Overdubbing)
                le.stop();
            else if (state == LoopState::Stopped)
                le.resume();
        }
        return true;
    }

    return false;
}

//==============================================================================
bool MainComponent::keyStateChanged (bool /*isKeyDown*/, juce::Component* /*originatingComponent*/)
{
    return false;
}

//==============================================================================
void MainComponent::setActiveTrack (int index)
{
    activeTrack = juce::jlimit (0, NUM_TRACKS - 1, index);

    for (int t = 0; t < NUM_TRACKS; ++t)
        trackRows[t]->setActive (t == activeTrack);

    // Update multiplier button visibility: show only on empty tracks when masterLoopLength > 0
    for (int t = 0; t < NUM_TRACKS; ++t)
        trackRows[t]->setMultiplierVisible (
            masterLoopLength > 0 && audioEngine.getLoopEngine (t).getState() == LoopState::Empty);

    resized();  // repositions MainButton inline with active track
}

//==============================================================================
void MainComponent::clearActiveTrack()
{
    auto& le = audioEngine.getLoopEngine (activeTrack);
    le.clear();
    trackRows[activeTrack]->flashClear();
    lastThumbnailFeedPos[activeTrack] = 0;

    // Check if we should reset masterLoopLength
    bool anyTrackHasContent = false;
    for (int t = 0; t < NUM_TRACKS; ++t)
        if (audioEngine.getLoopEngine (t).getState() != LoopState::Empty)
            anyTrackHasContent = true;
    if (!anyTrackHasContent)
        masterLoopLength = 0;

    updateTrackVisibility();
}

//==============================================================================
void MainComponent::clearAllTracks()
{
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        audioEngine.getLoopEngine (t).clear();
        trackRows[t]->flashClear();
        lastThumbnailFeedPos[t] = 0;
    }
    masterLoopLength = 0;
    updateTrackVisibility();
}

//==============================================================================
void MainComponent::updateTrackVisibility()
{
    // All 4 tracks always visible
    for (int t = 0; t < NUM_TRACKS; ++t)
        trackRows[t]->setVisible (true);
    resized();
}

//==============================================================================
void MainComponent::rebuildLayerThumbnails (int trackIndex)
{
    auto& le = audioEngine.getLoopEngine (trackIndex);
    trackRows[trackIndex]->rebuildLayerThumbnails (
        le.getLayerSnapshots(), le.getLoopLengthSamples(), le.getCurrentSampleRate());
}

//==============================================================================
void MainComponent::timerCallback()
{
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    auto& audioState = audioEngine.getAudioState();

    if (audioState.sampleRateChanged.exchange (false, std::memory_order_relaxed))
    {
        clearAllTracks();
        sampleRateNoticeLabel.setText ("Sample rate changed - loops cleared",
                                       juce::dontSendNotification);
        sampleRateNoticeEndMs = nowMs + 3000.0;
    }

    sampleRateNoticeLabel.setVisible (nowMs < sampleRateNoticeEndMs);

    // Read connection state
    displayConnected = audioState.deviceConnected.load (std::memory_order_relaxed);

    // Read and decay peak level
    float newPeak = audioState.inputPeakLevel.exchange (0.0f, std::memory_order_relaxed);
    inputMeter.setPeak (newPeak, nowMs);

    // Read round-trip latency
    displayLatencyMs = audioState.roundTripLatencyMs.load (std::memory_order_relaxed);
    const double displaySampleRate = audioState.currentSampleRate.load (std::memory_order_relaxed);
    const int measuredLatencySamples =
        audioState.measuredLatencySamples.load (std::memory_order_relaxed);
    const int latencyMeasureStatus =
        audioState.latencyMeasureStatus.load (std::memory_order_relaxed);
    latencyDisplay.setLatency (displayLatencyMs,
                               measuredLatencySamples,
                               latencyMeasureStatus,
                               displaySampleRate);

    // Check CPU and glitch flag
    double cpuUsage = audioEngine.getDeviceManager().getCpuUsage();
    bool glitchFlag = audioState.glitchDetected.exchange (false, std::memory_order_relaxed);
    if (cpuUsage > 0.85 || glitchFlag)
        glitchIndicator.flash();

    // Show/hide "no device" label and meter based on connection
    noDeviceLabel .setVisible (!displayConnected);
    inputMeter    .setVisible ( displayConnected);
    latencyDisplay.setVisible ( displayConnected);
    measureLatencyButton.setVisible (displayConnected);
    measureLatencyButton.setEnabled (
        displayConnected
        && latencyMeasureStatus != static_cast<int> (LatencyMeasureStatus::Measuring));

    // ------------------------------------------------------------------
    // Poll all 4 track states
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        auto& ts    = audioEngine.getTrackState (t);
        auto& le    = audioEngine.getLoopEngine (t);
        auto state  = static_cast<LoopState> (ts.loopState.load (std::memory_order_relaxed));
        int64_t pos = ts.playbackPos.load (std::memory_order_relaxed);
        int64_t len = ts.loopLength.load  (std::memory_order_relaxed);
        float frac  = (len > 0) ? static_cast<float> (pos) / static_cast<float> (len) : 0.0f;
        bool undoA  = ts.undoAvailable.load (std::memory_order_relaxed);
        bool redoA  = ts.redoAvailable.load (std::memory_order_relaxed);

        trackRows[t]->updateLoopState (state, frac, undoA, redoA, nowMs);

        // Feed waveform thumbnail during recording or overdubbing
        if (state == LoopState::Recording || state == LoopState::Overdubbing)
        {
            int64_t recPos = ts.recordPos.load (std::memory_order_acquire);
            if (recPos > lastThumbnailFeedPos[t])
            {
                const float* data = le.getLoopBuffer().getReadPointer (0, (int) lastThumbnailFeedPos[t]);
                int count = (int) (recPos - lastThumbnailFeedPos[t]);
                trackRows[t]->feedThumbnail (data, lastThumbnailFeedPos[t], count);
                lastThumbnailFeedPos[t] = recPos;
            }
        }
    }

    // Update MainButton display state from active track
    auto activeState = audioEngine.getLoopEngine (activeTrack).getState();
    mainButton->setLoopState (activeState);

    // Update control button enabled states based on active track
    auto& activeTs = audioEngine.getTrackState (activeTrack);
    undoButton .setEnabled (activeTs.undoAvailable.load (std::memory_order_relaxed));
    redoButton .setEnabled (activeTs.redoAvailable.load (std::memory_order_relaxed));
    clearButton.setEnabled (activeState != LoopState::Empty);
    stopButton .setEnabled (activeState == LoopState::Playing
                            || activeState == LoopState::Overdubbing
                            || activeState == LoopState::Stopped);

    // Trigger repaint for background/title
    repaint();
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    // Dark navy background
    g.fillAll (juce::Colour (0xff1a1a2e));
}

//==============================================================================
void MainComponent::resized()
{
    const int w      = getWidth();
    const int h      = getHeight();
    const int margin = 12;

    // ------------------------------------------------------------------
    // Row heights
    const int titleH   = 44;
    const int deviceH  = 56;
    const int bufferH  = 44;
    const int controlH = 72;   // meter + knobs + main button + control buttons
    const int glitchSz = 16;
    const int trackH   = 90;   // height of each visible track row
    const int btnSz    = 60;   // MainButton circle size

    int y = margin;

    // ------------------------------------------------------------------
    // Title (left-aligned) + glitch indicator (right)
    titleLabel.setBounds (margin, y, w - margin * 2 - glitchSz - 8, titleH);
    glitchIndicator.setBounds (w - margin - glitchSz, y + (titleH - glitchSz) / 2,
                               glitchSz, glitchSz);
    y += titleH + margin / 2;

    // ------------------------------------------------------------------
    // Device selectors -- full width
    deviceSelector.setBounds (margin, y, w - margin * 2, deviceH);
    y += deviceH + margin / 2;

    // ------------------------------------------------------------------
    // Buffer size selector (left third) + latency display (right)
    const int bufferW  = (w - margin * 2) / 3;
    const int measureW = 88;
    const int latencyW = w - margin * 2 - bufferW - measureW - 16;
    bufferSizeSelector.setBounds (margin, y, bufferW, bufferH);
    latencyDisplay.setBounds (margin + bufferW + 8, y + (bufferH - 20) / 2, latencyW, 20);
    measureLatencyButton.setBounds (w - margin - measureW,
                                    y + (bufferH - 28) / 2,
                                    measureW,
                                    28);
    y += bufferH + margin / 2;

    // ------------------------------------------------------------------
    // Track rows stacked vertically (visible tracks only)
    // MainButton is positioned to the left of the active track row
    const int mainBtnX = margin;
    const int trackX   = margin + btnSz + margin;
    const int trackW   = w - trackX - margin;

    int trackAreaY = y;  // remember where tracks start for "no device" label
    int activeTrackY = y;  // will be updated as we lay out visible tracks

    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        if (t == activeTrack)
            activeTrackY = y;

        trackRows[t]->setBounds (trackX, y, trackW, trackH);
        y += trackH + margin / 2;
    }

    // Position MainButton inline with active track row (vertically centered)
    mainButton->setBounds (mainBtnX,
                           activeTrackY + (trackH - btnSz) / 2,
                           btnSz, btnSz);

    // "No device" label -- centred in track area
    noDeviceLabel.setBounds (trackX, trackAreaY, trackW, 40);
    sampleRateNoticeLabel.setBounds (trackX, trackAreaY + 44, trackW, 30);

    // ------------------------------------------------------------------
    // Control bar at the bottom: [Meter] [InputGain] [Monitor] [UNDO] [REDO] [CLEAR] [STOP]
    y = h - controlH - margin;

    const int meterW    = 24;
    const int knobW     = 72;
    const int knobH     = controlH;
    const int smallBtnW = 60;
    const int smallBtnH = 28;

    int cx = margin;

    inputMeter.setBounds (cx, y, meterW, controlH);
    cx += meterW + 8;

    inputGainKnob->setBounds (cx, y, knobW, knobH);
    cx += knobW + 8;

    monitorVolumeKnob->setBounds (cx, y, knobW, knobH);
    cx += knobW + 12;

    // Small control buttons in two rows
    int btnY1 = y + (controlH - smallBtnH * 2 - 4) / 2;
    int btnY2 = btnY1 + smallBtnH + 4;

    undoButton .setBounds (cx,                  btnY1, smallBtnW, smallBtnH);
    redoButton .setBounds (cx + smallBtnW + 4,  btnY1, smallBtnW, smallBtnH);
    clearButton.setBounds (cx,                  btnY2, smallBtnW, smallBtnH);
    stopButton .setBounds (cx + smallBtnW + 4,  btnY2, smallBtnW, smallBtnH);
}
