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

    // ------------------------------------------------------------------
    // Phase 2 Plan 02: Loop track visualization
    addAndMakeVisible (loopTrack);

    // Main control button -- R key events routed via addKeyListener
    addAndMakeVisible (mainButton);

    // Required for keyStateChanged to reach MainButton via addKeyListener
    setWantsKeyboardFocus (true);
    // Route key events to MainButton (gesture detection) and this component (Cmd+Z)
    addKeyListener (&mainButton);
    addKeyListener (this);

    // Wire MainButton gesture callbacks
    mainButton.onSingleTap  = [this]() { handleMainButtonTap(); };
    mainButton.onDoubleTap  = [this]() { handleMainButtonDoubleTap(); };
    mainButton.onLongPress  = [this]() { handleMainButtonLongPress(); };

    // ------------------------------------------------------------------
    // Control buttons: style and wire callbacks
    auto styleButton = [](juce::TextButton& btn)
    {
        btn.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2a2a3e));
        btn.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
        btn.setColour (juce::TextButton::textColourOnId, juce::Colours::white);
    };

    styleButton (clearButton);
    styleButton (undoButton);
    styleButton (redoButton);
    styleButton (stopButton);

    addAndMakeVisible (clearButton);
    addAndMakeVisible (undoButton);
    addAndMakeVisible (redoButton);
    addAndMakeVisible (stopButton);

    clearButton.onClick = [this]()
    {
        audioEngine.getLoopEngine().clear();
        loopTrack.flashClear();
        lastThumbnailFeedPos = 0;
    };

    undoButton.onClick = [this]()
    {
        auto& le = audioEngine.getLoopEngine();
        le.undoOverdub();
        // Rebuild all layer thumbnails -- undo removes the overdub layer
        loopTrack.rebuildLayerThumbnails (le.getLayerSnapshots(),
            le.getLoopLengthSamples(), le.getCurrentSampleRate());
    };

    redoButton.onClick = [this]()
    {
        auto& le = audioEngine.getLoopEngine();
        le.redoOverdub();
        // Rebuild all layer thumbnails -- redo restores the overdub layer
        loopTrack.rebuildLayerThumbnails (le.getLayerSnapshots(),
            le.getLoopLengthSamples(), le.getCurrentSampleRate());
    };

    stopButton.onClick = [this]()
    {
        auto& le = audioEngine.getLoopEngine();
        auto state = le.getState();
        if (state == LoopState::Stopped)
            le.resume();
        else if (state == LoopState::Playing || state == LoopState::Overdubbing)
            le.stop();
    };

    // Initial button states
    undoButton.setEnabled (false);
    redoButton.setEnabled (false);
    clearButton.setEnabled (false);

    // ------------------------------------------------------------------
    // Poll audio state at 30 fps for smooth UI updates
    startTimerHz (30);

    // Set size LAST -- triggers resized() which requires all components to exist
    setSize (800, 600);
}

MainComponent::~MainComponent()
{
    stopTimer();
    removeKeyListener (&mainButton);
    removeKeyListener (this);
    audioEngine.shutdown();
}

//==============================================================================
void MainComponent::handleMainButtonTap()
{
    auto& le = audioEngine.getLoopEngine();
    auto state = le.getState();

    switch (state)
    {
        case LoopState::Empty:
            le.startRecording();
            loopTrack.startThumbnailRecording (le.getCurrentSampleRate());
            lastThumbnailFeedPos = 0;
            break;

        case LoopState::Recording:
            le.stopRecordingAndPlay();
            // Rebuild layer thumbnails from the completed base recording
            loopTrack.rebuildLayerThumbnails (le.getLayerSnapshots(),
                le.getLoopLengthSamples(), le.getCurrentSampleRate());
            break;

        case LoopState::Playing:
            le.startOverdub();
            // No thumbnail rebuild here -- overdub layer captured on stopOverdub
            break;

        case LoopState::Overdubbing:
            le.stopOverdub();
            // Rebuild layer thumbnails -- overdub layer now captured in layerSnapshots[1]
            loopTrack.rebuildLayerThumbnails (le.getLayerSnapshots(),
                le.getLoopLengthSamples(), le.getCurrentSampleRate());
            break;

        case LoopState::Stopped:
            le.resume();
            break;
    }
}

//==============================================================================
void MainComponent::handleMainButtonDoubleTap()
{
    auto& le = audioEngine.getLoopEngine();
    auto state = le.getState();

    if (state == LoopState::Playing || state == LoopState::Overdubbing)
    {
        le.stop();
    }
    else if (state == LoopState::Empty)
    {
        // Double-tap while empty = clear (per CONTEXT.md)
        le.clear();
        loopTrack.flashClear();
    }
}

//==============================================================================
void MainComponent::handleMainButtonLongPress()
{
    auto& le = audioEngine.getLoopEngine();
    auto state = le.getState();

    // 2+ layers: undo the overdub (remove most recent layer)
    if (audioEngine.getAudioState().undoAvailable.load (std::memory_order_relaxed))
    {
        le.undoOverdub();
        loopTrack.rebuildLayerThumbnails (le.getLayerSnapshots(),
            le.getLoopLengthSamples(), le.getCurrentSampleRate());
    }
    // 1 layer only: clear the whole track
    else if (state != LoopState::Empty && state != LoopState::Recording)
    {
        le.clear();
        loopTrack.flashClear();
        lastThumbnailFeedPos = 0;
    }
}

//==============================================================================
bool MainComponent::keyPressed (const juce::KeyPress& key, juce::Component* /*originatingComponent*/)
{
    // Cmd+Shift+Z = redo
    if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown()
        && key.getKeyCode() == 'Z')
    {
        auto& le = audioEngine.getLoopEngine();
        le.redoOverdub();
        loopTrack.rebuildLayerThumbnails (le.getLayerSnapshots(),
            le.getLoopLengthSamples(), le.getCurrentSampleRate());
        return true;
    }

    // Cmd+Z = undo
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'Z')
    {
        auto& le = audioEngine.getLoopEngine();
        le.undoOverdub();
        loopTrack.rebuildLayerThumbnails (le.getLayerSnapshots(),
            le.getLoopLengthSamples(), le.getCurrentSampleRate());
        return true;
    }

    // Spacebar = stop / resume (same as stop button)
    if (key.getKeyCode() == juce::KeyPress::spaceKey)
    {
        auto& le = audioEngine.getLoopEngine();
        auto state = le.getState();
        if (state == LoopState::Playing || state == LoopState::Overdubbing)
            le.stop();
        else if (state == LoopState::Stopped)
            le.resume();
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
void MainComponent::timerCallback()
{
    auto& state = audioEngine.getAudioState();

    // Read connection state
    displayConnected = state.deviceConnected.load (std::memory_order_relaxed);

    // Read and decay peak level (exchange to 0; decay handled in InputMeterComponent)
    float newPeak = state.inputPeakLevel.exchange (0.0f, std::memory_order_relaxed);
    inputMeter.setPeak (newPeak);

    // Read round-trip latency
    displayLatencyMs = state.roundTripLatencyMs.load (std::memory_order_relaxed);
    latencyDisplay.setLatencyMs (displayLatencyMs);

    // Check CPU and glitch flag
    double cpuUsage  = audioEngine.getDeviceManager().getCpuUsage();
    bool glitchFlag  = state.glitchDetected.exchange (false, std::memory_order_relaxed);
    if (cpuUsage > 0.85 || glitchFlag)
        glitchIndicator.flash();

    // Show/hide "no device" label and meter based on connection
    noDeviceLabel.setVisible (!displayConnected);
    inputMeter   .setVisible ( displayConnected);
    latencyDisplay.setVisible ( displayConnected);

    // ------------------------------------------------------------------
    // Poll loop state
    auto& le = audioEngine.getLoopEngine();
    auto loopState = le.getState();

    int64_t pos = state.playbackPos.load (std::memory_order_relaxed);
    int64_t len = state.loopLength.load  (std::memory_order_relaxed);
    float fraction = (len > 0) ? static_cast<float> (pos) / static_cast<float> (len) : 0.0f;

    bool undoAvail = state.undoAvailable.load (std::memory_order_relaxed);
    bool redoAvail = state.redoAvailable.load (std::memory_order_relaxed);

    loopTrack.updateState (loopState, fraction, undoAvail, redoAvail);
    mainButton.setLoopState (loopState);

    // Feed waveform thumbnail during recording (feeds into layerThumbnails[0])
    if (loopState == LoopState::Recording)
    {
        int64_t recPos = state.recordPos.load (std::memory_order_relaxed);
        if (recPos > lastThumbnailFeedPos)
        {
            const float* data = le.getLoopBuffer().getReadPointer (0, (int) lastThumbnailFeedPos);
            int count = (int) (recPos - lastThumbnailFeedPos);
            loopTrack.feedThumbnail (data, lastThumbnailFeedPos, count);
            lastThumbnailFeedPos = recPos;
        }
    }

    // Enable/disable undo/redo buttons
    undoButton.setEnabled (undoAvail);
    redoButton.setEnabled (redoAvail);

    // Enable/disable stop button (only when playing or overdubbing or stopped)
    bool canStop   = (loopState == LoopState::Playing || loopState == LoopState::Overdubbing);
    bool canResume = (loopState == LoopState::Stopped);
    stopButton.setEnabled (canStop || canResume);
    stopButton.setButtonText (canResume ? "PLAY" : "STOP");

    // Enable clear only when not empty and not recording
    clearButton.setEnabled (loopState != LoopState::Empty && loopState != LoopState::Recording);

    // Trigger a repaint for the background (title, status)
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
    const int titleH    = 44;
    const int deviceH   = 56;
    const int bufferH   = 44;
    const int controlH  = 72; // meter + knobs + main button + control buttons
    const int glitchSz  = 16;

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
    const int latencyW = w - margin * 2 - bufferW - 8;

    bufferSizeSelector.setBounds (margin, y, bufferW, bufferH);
    latencyDisplay.setBounds (margin + bufferW + 8, y + (bufferH - 20) / 2, latencyW, 20);
    y += bufferH + margin / 2;

    // ------------------------------------------------------------------
    // Loop track component -- fills remaining space above the control bar
    int trackBottom = h - controlH - margin * 2;
    int trackH = trackBottom - y;
    if (trackH < 80) trackH = 80;
    loopTrack.setBounds (margin, y, w - margin * 2, trackH);
    y += trackH + margin / 2;

    // ------------------------------------------------------------------
    // Control bar: [Meter] [InputGain] [Monitor] [MainButton] [UNDO] [REDO] [CLEAR] [STOP]
    // "No device" label -- centred in loop track area when shown
    noDeviceLabel.setBounds (margin, h / 3, w - margin * 2, 40);

    const int meterW      = 24;
    const int knobW       = 72;
    const int knobH       = controlH;
    const int btnSz       = controlH;     // main button circle
    const int smallBtnW   = 60;
    const int smallBtnH   = 28;

    int cx = margin;

    inputMeter.setBounds (cx, y, meterW, controlH);
    cx += meterW + 8;

    inputGainKnob->setBounds (cx, y, knobW, knobH);
    cx += knobW + 8;

    monitorVolumeKnob->setBounds (cx, y, knobW, knobH);
    cx += knobW + 12;

    // Main button (circle)
    mainButton.setBounds (cx, y, btnSz, btnSz);
    cx += btnSz + 12;

    // Small control buttons stacked in two rows if needed, or laid horizontally
    int btnY1 = y + (controlH - smallBtnH * 2 - 4) / 2;
    int btnY2 = btnY1 + smallBtnH + 4;

    undoButton.setBounds  (cx,              btnY1, smallBtnW, smallBtnH);
    redoButton.setBounds  (cx + smallBtnW + 4, btnY1, smallBtnW, smallBtnH);
    clearButton.setBounds (cx,              btnY2, smallBtnW, smallBtnH);
    stopButton.setBounds  (cx + smallBtnW + 4, btnY2, smallBtnW, smallBtnH);
}
