#include "MainComponent.h"

//==============================================================================
MainComponent::MainComponent()
{
    setLookAndFeel (&lookAndFeel);
    addAndMakeVisible (playContainer);

    // Initialise the audio engine -- restores saved device state, starts callback
    audioEngine.initialise();

    // ------------------------------------------------------------------
    // Title label
    titleLabel.setText ("STACKR", juce::dontSendNotification);
    titleLabel.setColour (juce::Label::textColourId, miggy::theme::fgPrimary);
    titleLabel.setFont (miggy::theme::displayFont (15.0f, true));
    titleLabel.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (titleLabel);

    // ------------------------------------------------------------------
    // Device selectors (input + output)
    // (hosted by the Audio page, see setupSongs())
    deviceSelector.setDeviceManager (&audioEngine.getDeviceManager());

    // Buffer size selector
    bufferSizeSelector.setDeviceManager (&audioEngine.getDeviceManager());

    // ------------------------------------------------------------------
    // Gain knobs -- constructed here so AudioState atomics are already valid
    inputGainKnob   = std::make_unique<GainKnob> ("Input Gain",
                                                   &audioEngine.getAudioState().inputGain);
    monitorVolumeKnob = std::make_unique<GainKnob> ("Monitor",
                                                     &audioEngine.getAudioState().monitorGain);
    inputGainKnob->persistTo (audioEngine.getUserSettings(), "inputGain");
    monitorVolumeKnob->persistTo (audioEngine.getUserSettings(), "monitorGain");
    playContainer.addAndMakeVisible (*inputGainKnob);
    playContainer.addAndMakeVisible (*monitorVolumeKnob);

    // ------------------------------------------------------------------
    // Input meter
    playContainer.addAndMakeVisible (inputMeter);

    // Latency display
    playContainer.addAndMakeVisible (latencyDisplay);

    // Glitch indicator
    addAndMakeVisible (glitchIndicator);

    // Tone strip (restores the saved Guitar Rig 7 chain asynchronously)
    toneStrip = std::make_unique<ToneStrip> (audioEngine);
    playContainer.addAndMakeVisible (*toneStrip);

    // Tempo strip: restore the saved tempo settings (never the BPM of loops -- those aren't saved).
    if (auto* settings = audioEngine.getUserSettings())
        if (settings->containsKey ("tempoState"))
        {
            tempo::TempoState saved;
            if (tempo::TempoState::fromJson (settings->getValue ("tempoState").toStdString(), saved))
                tempoState = saved;
        }
    playContainer.addAndMakeVisible (tempoStrip);
    tempoStrip.onToggleMode = [this] { changeMode(); };
    tempoStrip.onBpmDown = [this] { setBpm (tempoState.bpm - 1.0); };
    tempoStrip.onBpmUp = [this] { setBpm (tempoState.bpm + 1.0); };
    tempoStrip.onBpmEntered = [this] (double v) { setBpm (v); };
    tempoStrip.onTap = [this] { tapTempoPressed(); };
    tempoStrip.onCycleSignature = [this]
    {
        if (tempoLocked()) { showNotice ("Tempo is locked while loops exist - clear all first"); return; }
        tempoState.beatsPerBar = tempoState.beatsPerBar >= tempo::MAX_BEATS_PER_BAR ? tempo::MIN_BEATS_PER_BAR
                                                                                    : tempoState.beatsPerBar + 1;
        applyTempoState (true);
    };
    tempoStrip.onCycleCountIn = [this]
    {
        if (tempoLocked()) { showNotice ("Count-in only applies before the first loop"); return; }
        tempoState.countInBars = (tempoState.countInBars + 1) % (tempo::MAX_COUNT_IN_BARS + 1);
        applyTempoState (true);
    };
    tempoStrip.onToggleClick = [this]
    {
        tempoState.metronomeOn = ! tempoState.metronomeOn;
        applyTempoState (true);
    };
    tempoStrip.onLevel = [this] (float v)
    {
        tempoState.clickLevel = v;
        applyTempoState (true);
    };
    tempoStrip.onBarsHalve = [this] { changeBars (1, 2); };
    tempoStrip.onBarsDouble = [this] { changeBars (2, 1); };
    applyTempoState (false);

    // ------------------------------------------------------------------
    // "No device" message label
    noDeviceLabel.setText ("Connect an audio interface to get started (Audio page)",
                           juce::dontSendNotification);
    noDeviceLabel.setColour (juce::Label::textColourId, miggy::theme::stateRec);
    noDeviceLabel.setFont (miggy::theme::labelFont (16.0f, true));
    noDeviceLabel.setJustificationType (juce::Justification::centred);
    noDeviceLabel.setVisible (false);
    addAndMakeVisible (noDeviceLabel);

    sampleRateNoticeLabel.setText ("", juce::dontSendNotification);
    sampleRateNoticeLabel.setColour (juce::Label::backgroundColourId,
                                     miggy::theme::bgLaneElevated);
    sampleRateNoticeLabel.setColour (juce::Label::textColourId,
                                     miggy::theme::stateOverdub);
    sampleRateNoticeLabel.setFont (miggy::theme::labelFont (13.0f, true));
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

        trackRows[t]->onGripGesture = [this, t] (TrackRowComponent::GroupGrip::Phase ph, juce::Point<int> pos)
        {
            onTrackDragGesture (t, ph, pos);
        };
        trackRows[t]->onContextMenu = [this, t] { showTrackMenu (t); };

        playContainer.addAndMakeVisible (*trackRows[t]);
    }

    // Group headers (strips above each group block; shown when there is more than one group or any non-Free mode)
    for (int g = 0; g < groups::MAX_GROUPS; ++g)
    {
        groupHeaders[g] = std::make_unique<GroupHeader>();
        groupHeaders[g]->onMenu = [this, g] { showGroupMenu (g); };
        playContainer.addChildComponent (*groupHeaders[g]);
    }
    groupDropZone.setInterceptsMouseClicks (false, false);
    playContainer.addChildComponent (groupDropZone);

    groupsPage = std::make_unique<GroupsPage>();
    groupsPage->onChanged = [this] (const groups::GroupsConfig& c) { applyGroupsConfig (c, true); };

    // Track rows are opaque and always-visible, so bring these two overlay
    // labels back in front of them (otherwise they're permanently hidden).
    noDeviceLabel.toFront (false);
    sampleRateNoticeLabel.toFront (false);

    // ------------------------------------------------------------------
    // Main control button -- R key events routed via addKeyListener
    mainButton = std::make_unique<MainButton>();

    mainButton->onSingleTap  = [this]() { handleMainButtonTap(); };

    playContainer.addAndMakeVisible (*mainButton);

    // Required for keyStateChanged to reach MainButton via addKeyListener
    setWantsKeyboardFocus (true);
    // Route key events to MainButton (gesture detection) and this component (number keys, Cmd+Z, etc.)
    addKeyListener (mainButton.get());
    addKeyListener (this);

    // ------------------------------------------------------------------
    // Control buttons: wire callbacks (styling comes from MiggyLookAndFeel)
    playContainer.addAndMakeVisible (clearButton);
    playContainer.addAndMakeVisible (undoButton);
    playContainer.addAndMakeVisible (redoButton);
    playContainer.addAndMakeVisible (stopButton);

    clearButton.onClick = [this]() { clearActiveTrack(); };

    undoButton.onClick = [this]()
    {
        undoActiveTrack();
    };

    redoButton.onClick = [this]()
    {
        redoActiveTrack();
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
    // MIDI pedal control (4-button footswitch -> per-track actions; see
    // docs/superpowers/specs/2026-09-10-midi-pedal-control-design.md)
    {
        PedalLayout initialLayout = PedalLayout::makeDefault();
        if (auto* settings = audioEngine.getUserSettings())
            if (settings->containsKey ("pedalLayout"))
                if (auto saved = PedalLayout::fromJson (settings->getValue ("pedalLayout").toStdString()))
                    initialLayout = *saved;
        defaultPedalLayout = initialLayout;

        midiPedalController = std::make_unique<MidiPedalController> (
            audioEngine.getDeviceManager(),
            std::make_shared<const PedalLayout> (initialLayout), *this);
        midiPedalController->start();
    }

    // ------------------------------------------------------------------
    // Restore the saved group config (needs every component to exist: it triggers a lane layout).
    // Settings written by the section version ("sectionLayout") are migrated by GroupsConfig::fromJson.
    {
        groups::GroupsConfig initial = groups::GroupsConfig::makeDefault();
        if (auto* settings = audioEngine.getUserSettings())
        {
            groups::GroupsConfig saved;
            if (settings->containsKey ("groupsConfig")
                && groups::GroupsConfig::fromJson (settings->getValue ("groupsConfig").toStdString(), saved))
                initial = saved;
            else if (settings->containsKey ("sectionLayout")
                     && groups::GroupsConfig::fromJson (settings->getValue ("sectionLayout").toStdString(), saved))
                initial = saved;     // migrated old layout; malformed data falls back to the default
        }
        applyGroupsConfig (initial, false);
    }

    // Initialize active track and visibility
    setActiveTrack (0);
    updateTrackVisibility();

    // ------------------------------------------------------------------
    // Sessions: controller + File menu + FILE button
    setupSessions();

    // Drums: controller + page (before the songs, whose restore applies a song's drums)
    setupDrums();

    // Songs, set lists, sidebar + pages (restores the saved song/set list; loads no audio)
    setupSongs();

    // Poll audio state at 60 fps for smooth UI updates
    lastPrepareEpoch = audioEngine.getAudioState().prepareEpoch.load (std::memory_order_relaxed);
    startTimerHz (60);

    // Set size LAST -- triggers resized() which requires all components to exist
    setSize (940, 820 + ToneStrip::preferredHeight + TempoStrip::preferredHeight);

    // Offer (never force) the previous session once the window is up.
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)]
    {
        if (safe != nullptr && safe->sessionController != nullptr)
            safe->sessionController->offerReopenLast();
    });
}

MainComponent::~MainComponent()
{
    stopTimer();
   #if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (nullptr);
   #endif
    sessionController.reset();   // waits for any in-flight save/load worker
    songController.reset();
    pedalSetupPage.reset();     // also ends any learn session
    removeKeyListener (mainButton.get());
    removeKeyListener (this);
    setLookAndFeel (nullptr);
    toneStrip->shutdown(); // closes plugin editor + saves chain before the engine goes away
    audioEngine.shutdown();
}

//==============================================================================
void MainComponent::handleMainButtonTap()
{
    handleMainButtonTap (activeTrack);
}

void MainComponent::handleMainButtonTap (int trackIndex)
{
    auto& le = audioEngine.getLoopEngine (trackIndex);
    auto state = le.getState();

    // Groups: activating a track in an exclusive/step group that isn't live queues a change to that group
    // (the audio thread executes it at the group's timing, sample-accurately).
    int queueGroupAfter = -1;
    lastPressWasQueueOnly = false;
    {
        auto& ctl = audioEngine.getGroups();
        const int grp = groupsConfig.groupForTrack (trackIndex);
        const auto plan = groups::planPress (groupsConfig, trackIndex, state, ctl.current(), ctl.queued(),
                                             otherSetGroupRecording (grp));
        switch (plan)
        {
            case groups::PressPlan::Proceed:
                break;
            case groups::PressPlan::QueueThenProceed:
                queueGroupAfter = grp;     // queued AFTER the track is armed/recording (the audio thread drops a change to an empty group)
                break;
            case groups::PressPlan::QueueOnly:
                if (! groupHasContentNow (grp)) return;
                ctl.requestSwitch (grp);
                lastPressWasQueueOnly = true;
                return;
            case groups::PressPlan::CancelQueueThenProceed:
                ctl.cancelSwitch();
                break;
            case groups::PressPlan::CancelQueueOnly:
                ctl.cancelSwitch();
                return;
            case groups::PressPlan::Refuse:
                showNotice ("Finish recording before switching groups");
                return;
        }
    }

    if (state == LoopState::Empty)
    {
        // Free-length recording; quantization happens on stop. With a master loop the start is
        // queued for the next master boundary (Boss RC style, sample-accurate in the audio thread).
        if (masterLoopLength > 0)
        {
            le.armRecordingAtBoundary();
        }
        else
        {
            const bool setMode = tempoState.mode == tempo::Mode::SetTempo;
            const bool drumsMayDrive = setMode && drumsOwnTempo();
            if (setMode && (tempoState.countInBars > 0 || drumsMayDrive))
            {
                // One count-in at a time: a second request would overwrite countInTrack and leave the
                // first track Armed with holdArm set forever.
                for (int t = 0; t < NUM_TRACKS; ++t)
                {
                    const auto other = audioEngine.getLoopEngine (t).getState();
                    if (other == LoopState::Armed || other == LoopState::Recording)
                    {
                        showNotice ("Finish the current count-in / recording first");
                        return;
                    }
                }
            }

            // Drums (M14): they may arm themselves for this recording (count-in from the drums, start with the
            // loop, or wait for their next downbeat when already playing). Arm BEFORE the recording starts.
            drums::DrumController::RecordPlan plan;
            if (drumsMayDrive)
            {
                publishTempoShape();
                plan = drumController->planFirstLoop (tempoState.countInBars);
            }
            const int countInBars = setMode ? (plan.countInBars >= 0 ? plan.countInBars : tempoState.countInBars) : 0;

            if (setMode && countInBars > 0)
            {
                // Count-in: arm-and-hold, then tell the audio thread. It plays the click (or the drums) for N bars
                // and starts the recording on the downbeat, sample-accurately (see TempoControl.h).
                publishTempoShape();
                le.armRecordingForCountIn();
                audioEngine.getTempo().requestCountIn (trackIndex, countInBars);
            }
            else
            {
                le.startRecording();
            }
        }
        trackRows[trackIndex]->startThumbnailRecording (
            audioEngine.getAudioState().currentSampleRate.load());
        lastThumbnailFeedPos[trackIndex] = 0;
    }
    else if (state == LoopState::Armed)
    {
        // A second press cancels the queued start. If the audio thread won the race and is
        // already recording, treat the press as the stop it now is.
        if (! le.cancelArm())
            handleMainButtonTap (trackIndex);
        else if (drumController != nullptr)
            drumController->cancelArm();
        lastThumbnailFeedPos[trackIndex] = 0;
    }
    else if (state == LoopState::Recording)
    {
        if (masterLoopLength == 0)
        {
            // First track defines master loop length. Set-tempo mode: whole bars, rounded like later
            // loops; Free mode: exactly as long as the press-to-press time.
            const bool onGrid = tempoState.mode == tempo::Mode::SetTempo && publishedShape.valid();
            if (onGrid)
                le.stopRecordingToGrid (publishedShape.barSamples(), tempo::MAX_BARS);
            else
                le.stopRecordingAndPlay();
            masterLoopLength = le.getLoopLengthSamples();
            masterTrackIndex = trackIndex;
            audioEngine.setMasterLength (masterLoopLength, trackIndex);   // before the (allocating) snapshot
            onMasterChanged();
            if (onGrid)
                le.captureSnapshotAfterGridStop();
        }
        else
        {
            // Subsequent tracks snap to nearest multiple of master length (1x-8x)
            le.stopRecordingQuantized (masterLoopLength, 8);
        }
        rebuildLayerThumbnails (trackIndex);
        updateTrackVisibility();
    }
    else if (state == LoopState::Playing)
    {
        le.startOverdub();
    }
    else if (state == LoopState::Overdubbing)
    {
        le.stopOverdub();
        rebuildLayerThumbnails (trackIndex);
    }
    else if (state == LoopState::Stopped)
    {
        le.resume();
    }

    if (queueGroupAfter >= 0)
    {
        // Recording into a group that is not live: the playing group keeps playing until the recording's own start
        // boundary (master boundary; right away when there is no master yet), then the change lands exactly there.
        const auto now = le.getState();
        if (now == LoopState::Armed || now == LoopState::Recording)
            audioEngine.getGroups().requestSwitch (queueGroupAfter,
                                                   masterLoopLength > 0 ? groups::TIMING_MASTER_BOUNDARY
                                                                        : (int) groups::Timing::Immediate);
    }
}

//==============================================================================
bool MainComponent::keyPressed (const juce::KeyPress& key, juce::Component* /*originatingComponent*/)
{
    // Session shortcuts (Cmd+N / O / S / Shift+S)
    {
        const auto mods = key.getModifiers();
        const int code = key.getKeyCode();
        if (mods.isCommandDown() && ! mods.isAltDown() && ! mods.isCtrlDown())
        {
            if (code == 'S') { if (mods.isShiftDown()) sessionController->saveAs(); else sessionController->save(); return true; }
            if (code == 'O' && ! mods.isShiftDown()) { sessionController->openSession(); return true; }
            if (code == 'N' && ! mods.isShiftDown()) { sessionController->newSession(); return true; }
        }
    }

    // Looper keys (1-4, space, delete, ...) only act on the Play page.
    if (currentPage != Page::Play)
        return false;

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
            vol = std::min (2.0f, vol + step);
        ts.volume.store (vol, std::memory_order_relaxed);
        trackRows[activeTrack]->setVolume (vol);
        return true;
    }

    // Cmd+Shift+Z = redo on active track
    if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown()
        && key.getKeyCode() == 'Z')
    {
        redoActiveTrack();
        return true;
    }

    // Cmd+Z = undo on active track
    if (key.getModifiers().isCommandDown() && key.getKeyCode() == 'Z')
    {
        undoActiveTrack();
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

    // T = tap tempo, M = metronome on/off (keyboard twins of the pedal action / strip chips)
    if (kc == 'T' && ! key.getModifiers().isAnyModifierKeyDown())
    {
        tapTempoPressed();
        return true;
    }
    if (kc == 'M' && ! key.getModifiers().isAnyModifierKeyDown())
    {
        tempoState.metronomeOn = ! tempoState.metronomeOn;
        applyTempoState (true);
        return true;
    }

    // N / B = next / previous step (keyboard twins of the pedal actions)
    if (kc == 'N' && ! key.getModifiers().isAnyModifierKeyDown())
    {
        stepGroups (+1);
        return true;
    }
    if (kc == 'B' && ! key.getModifiers().isAnyModifierKeyDown())
    {
        stepGroups (-1);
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
            else if (state == LoopState::Stopped && trackMayPlayNow (t))
                le.resume();
            else if (state == LoopState::Armed)
                le.cancelArm();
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
    clearTrack (activeTrack);
}

void MainComponent::clearTrack (int trackIndex)
{
    auto& le = audioEngine.getLoopEngine (trackIndex);
    le.clear();
    if (drumController != nullptr)
        drumController->cancelArm();   // a drum start waiting for this recording
    trackRows[trackIndex]->flashClear();
    lastThumbnailFeedPos[trackIndex] = 0;

    // Check if we should reset masterLoopLength
    bool anyTrackHasContent = false;
    for (int t = 0; t < NUM_TRACKS; ++t)
        if (audioEngine.getLoopEngine (t).getState() != LoopState::Empty)
            anyTrackHasContent = true;
    if (!anyTrackHasContent)
    {
        ++loopEpochCounter;
        masterLoopLength = 0;
        masterTrackIndex = 0;
        audioEngine.setMasterLength (0, 0);
        onMasterChanged();
    }

    updateTrackVisibility();
}

//==============================================================================
void MainComponent::onPedalAction (const PedalActionRef& action, PedalGesture gesture, int buttonIndex)
{
    if (action.takesTrack() && ! juce::isPositiveAndBelow (action.track, NUM_TRACKS))
        return;

    // Only a TrackCycle tap arms the "revert on DoubleTap" behaviour; any other
    // non-track action may have changed things, so disarm every track
    // (track actions manage their own track's flag).
    if (! action.takesTrack())
        for (auto& c : lastPedalCycle) c.button = -1;

    switch (action.id)
    {
        case PedalActionId::None:
            break;

        case PedalActionId::TrackCycle:
            pedalTrackCycle (action.track, buttonIndex);
            break;

        case PedalActionId::TrackStop:
            pedalTrackStop (action.track, gesture, buttonIndex);
            break;

        case PedalActionId::TrackClear:
            lastPedalCycle[(size_t) action.track].button = -1;
            setActiveTrack (action.track);
            clearTrack (action.track);
            break;

        case PedalActionId::Undo:
            undoActiveTrack();
            break;

        case PedalActionId::Redo:
            redoActiveTrack();
            break;

        case PedalActionId::StopAll:
            pedalStopAll();
            break;

        case PedalActionId::ResumeAll:
            pedalResumeAll();
            break;

        case PedalActionId::SelectNextTrack:
            setActiveTrack ((activeTrack + 1) % NUM_TRACKS);
            break;

        case PedalActionId::SelectPrevTrack:
            setActiveTrack ((activeTrack + NUM_TRACKS - 1) % NUM_TRACKS);
            break;

        case PedalActionId::NextTone:  toneStrip->nextTone();  break;
        case PedalActionId::PrevTone:  toneStrip->prevTone();  break;
        case PedalActionId::FirstTone: toneStrip->firstTone(); break;

        case PedalActionId::SwitchGroup:
            switchToGroup (action.track, gesture == PedalGesture::DoubleTap);
            break;

        case PedalActionId::NextStep:
            stepGroups (+1);
            break;

        case PedalActionId::PrevStep:
            stepGroups (-1);
            break;

        case PedalActionId::NextSong:
            if (songController != nullptr) songController->stepSong (+1);
            break;
        case PedalActionId::PrevSong:
            if (songController != nullptr) songController->stepSong (-1);
            break;

        case PedalActionId::DrumsStartStop:
            if (drumController != nullptr) drumController->toggleStartStop();
            break;
        case PedalActionId::DrumsFill:
            if (drumController != nullptr) drumController->playFill();
            break;

        case PedalActionId::TapTempo:
            tapTempoPressed();
            break;
    }
}

void MainComponent::pedalTrackCycle (int trackIndex, int buttonIndex)
{
    // Act-on-press: this runs on press-down. Remember the pre-tap state so a
    // DoubleTap arriving next can revert it (PedalDoubleTapPlan).
    stateBeforeLastPedalTap[(size_t) trackIndex] = audioEngine.getLoopEngine (trackIndex).getState();
    lastPedalCycle[(size_t) trackIndex] = { buttonIndex, juce::Time::getMillisecondCounterHiRes() };

    setActiveTrack (trackIndex);
    handleMainButtonTap (trackIndex);
    lastTapQueuedGroup[(size_t) trackIndex] = lastPressWasQueueOnly;
}

void MainComponent::pedalTrackStop (int trackIndex, PedalGesture gesture, int buttonIndex)
{
    setActiveTrack (trackIndex);
    auto& le = audioEngine.getLoopEngine (trackIndex);
    auto live = le.getState();

    const auto last = lastPedalCycle[(size_t) trackIndex];
    const bool revertsFirstTap = gesture == PedalGesture::DoubleTap
                              && last.button == buttonIndex
                              && juce::Time::getMillisecondCounterHiRes() - last.timeMs
                                     <= (double) PedalConfig::DOUBLE_TAP_WINDOW_MS + 150.0;
    lastPedalCycle[(size_t) trackIndex].button = -1;

    // Double-tap on a track whose first tap only queued a group change = switch to that group NOW.
    if (revertsFirstTap && lastTapQueuedGroup[(size_t) trackIndex])
    {
        lastTapQueuedGroup[(size_t) trackIndex] = false;
        const int grp = groupsConfig.groupForTrack (trackIndex);
        auto& ctl = audioEngine.getGroups();
        if (ctl.queued() == grp)
            ctl.requestSwitch (grp, (int) groups::Timing::Immediate);
        return;
    }
    lastTapQueuedGroup[(size_t) trackIndex] = false;

    // The first tap may have queued a group change together with a record start (Empty track in another set group):
    // the revert takes that back too.
    if (revertsFirstTap)
    {
        auto& groupCtl = audioEngine.getGroups();
        if (groupCtl.queued() >= 0 && groupCtl.queued() == groupsConfig.groupForTrack (trackIndex))
            groupCtl.cancelSwitch();
    }

    if (! revertsFirstTap)
    {
        if (live == LoopState::Playing || live == LoopState::Overdubbing)
            le.stop();
        return;
    }

    // The first tap of this pair already took effect (act-on-press). End up where
    // the old DoubleTap ("stop the track") would have from the pre-tap state.
    const auto plan = PedalDoubleTapPlan::forStateBeforeFirstTap (stateBeforeLastPedalTap[(size_t) trackIndex]);

    if (plan.revert == PedalDoubleTapPlan::Revert::CancelRecording
        && (live == LoopState::Recording || live == LoopState::Armed))
    {
        clearTrack (trackIndex);   // back to Empty (also resets master length if nothing else has content)
        return;
    }

    if (plan.revert == PedalDoubleTapPlan::Revert::CancelOverdub && live == LoopState::Overdubbing)
    {
        le.cancelOverdub();        // restores the pre-overdub loop; no audible remnant
        rebuildLayerThumbnails (trackIndex);
        live = le.getState();
    }

    if (plan.stopAfter && (live == LoopState::Playing || live == LoopState::Overdubbing
                           || live == LoopState::Stopped))
        le.stop();
}

void MainComponent::pedalStopAll()
{
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        auto& le = audioEngine.getLoopEngine (t);
        const auto s = le.getState();
        if (s == LoopState::Playing || s == LoopState::Overdubbing)
            le.stop();
    }
}

void MainComponent::pedalResumeAll()
{
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        auto& le = audioEngine.getLoopEngine (t);
        if (le.getState() == LoopState::Stopped && trackMayPlayNow (t))
            le.resume();
    }
}

//==============================================================================
void MainComponent::applyPedalLayout (const PedalLayout& layout)
{
    // Persists the DEFAULT layout (songs keep their own override in their file) and makes it live.
    defaultPedalLayout = layout;
    if (auto* settings = audioEngine.getUserSettings())
    {
        settings->setValue ("pedalLayout", juce::String (layout.toJson()));
        settings->saveIfNeeded();
    }
    midiPedalController->setLayout (std::make_shared<const PedalLayout> (layout));
}

//==============================================================================
// Undo/redo of the active track's last overdub. LoopEngine ignores calls without history or in an
// unsuitable state (Empty/Armed/Recording); guard here too so we only rebuild thumbnails on a real change.
void MainComponent::undoActiveTrack()
{
    auto& le = audioEngine.getLoopEngine (activeTrack);
    if (! le.getTrackState().undoAvailable.load (std::memory_order_relaxed))
        return;
    le.undoOverdub();
    rebuildLayerThumbnails (activeTrack);
}

void MainComponent::redoActiveTrack()
{
    auto& le = audioEngine.getLoopEngine (activeTrack);
    if (! le.getTrackState().redoAvailable.load (std::memory_order_relaxed))
        return;
    le.redoOverdub();
    rebuildLayerThumbnails (activeTrack);
}

void MainComponent::clearAllTracks()
{
    if (drumController != nullptr)
        drumController->cancelArm();
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        audioEngine.getLoopEngine (t).clear();
        trackRows[t]->flashClear();
        lastThumbnailFeedPos[t] = 0;
    }
    ++loopEpochCounter;
    masterLoopLength = 0;
    masterTrackIndex = 0;
    audioEngine.setMasterLength (0, 0);
    onMasterChanged();
    audioEngine.getGroups().setCurrent (defaultCurrentGroup());   // drops any queued change
    updateTrackVisibility();
}

//==============================================================================
// Track groups (M12)

int MainComponent::defaultCurrentGroup() const
{
    auto& self = const_cast<MainComponent&> (*this);
    int firstUsed = -1;
    for (int g = 0; g < groups::MAX_GROUPS; ++g)
    {
        if (! groupsConfig.inSet (g) || groupsConfig.trackCount (g) == 0)
            continue;
        if (firstUsed < 0)
            firstUsed = g;
        if (self.groupHasContentNow (g))
            return g;
    }
    return firstUsed;
}

bool MainComponent::groupHasContentNow (int group)
{
    for (int t = 0; t < NUM_TRACKS; ++t)
        if (groupsConfig.groupForTrack (t) == group && audioEngine.getLoopEngine (t).getState() != LoopState::Empty)
            return true;
    return false;
}

bool MainComponent::trackMayPlayNow (int trackIndex)
{
    const int g = groupsConfig.groupForTrack (trackIndex);
    return ! groupsConfig.inSet (g) || g == audioEngine.getGroups().current();
}

bool MainComponent::otherSetGroupRecording (int targetGroup)
{
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        const int g = groupsConfig.groupForTrack (t);
        if (g != targetGroup && groupsConfig.inSet (g) && audioEngine.getLoopEngine (t).getState() == LoopState::Recording)
            return true;
    }
    return false;
}

void MainComponent::applyGroupsConfig (const groups::GroupsConfig& in, bool persist)
{
    auto l = in;
    l.normalise();
    const auto old = groupsConfig;
    auto& ctl = audioEngine.getGroups();
    groupsConfig = l;

    // Membership or a mode changed: the queue, repeat counter and "let it finish" marks are reset. Any other edit
    // (rename, timing, transitions, repeats ...) leaves a queued change and the running count alone.
    bool reset = old.groupOf != l.groupOf;
    for (int g = 0; g < groups::MAX_GROUPS; ++g)
        reset = reset || old.g[(size_t) g].mode != l.g[(size_t) g].mode;

    // Keep "live" on the same TRACKS: map every old group to the new group that holds its first track.
    std::array<int, groups::MAX_GROUPS> remap {};
    for (int g = 0; g < groups::MAX_GROUPS; ++g)
    {
        const int t0 = old.firstTrack (g);
        remap[(size_t) g] = t0 >= 0 ? l.groupForTrack (t0) : -1;
    }
    // Fallback live group: whatever is sounding in an exclusive/step group, else the first one with content.
    int fallback = -1;
    for (int t = 0; t < NUM_TRACKS && fallback < 0; ++t)
    {
        const auto st = audioEngine.getLoopEngine (t).getState();
        if ((st == LoopState::Playing || st == LoopState::Overdubbing || st == LoopState::Recording)
            && l.inSet (l.groupForTrack (t)))
            fallback = l.groupForTrack (t);
    }
    if (fallback < 0)
        fallback = defaultCurrentGroup();

    auto* device = audioEngine.getDeviceManager().getCurrentAudioDevice();
    if (device != nullptr && device->isPlaying())
    {
        // The audio thread applies the hand-over atomically at its next block (so an automatic advance that lands
        // meanwhile is never overwritten) and fades out anything it finds sounding outside the live group (no click).
        ctl.applyConfig (l, remap, fallback, reset);
    }
    else
    {
        // No audio thread running: nothing can race, set everything now (also keeps the UI right).
        const int oldCur = ctl.current();
        ctl.publish (l);
        int cur = (oldCur >= 0) ? remap[(size_t) oldCur] : -1;
        if (cur < 0 || ! l.inSet (cur))
            cur = fallback;
        if (reset)
            ctl.setCurrent (cur);
        else
            ctl.setCurrentFromAudio (cur, false);
    }

    if (persist)
        if (auto* settings = audioEngine.getUserSettings())
        {
            settings->setValue ("groupsConfig", juce::String (l.toJson()));
            settings->saveIfNeeded();
        }

    if (groupsPage != nullptr)
        groupsPage->setConfig (l);
    refreshGroupUi();
    layoutLanes (true);
}

void MainComponent::refreshGroupUi()
{
    auto& ctl = audioEngine.getGroups();
    const int cur = ctl.current(), queued = ctl.queued();
    const auto& cfg = groupsConfig;

    for (int g = 0; g < groups::MAX_GROUPS; ++g)
    {
        if (! groupHeaders[g]->isVisible())
            continue;
        GroupHeader::Info info;
        info.index = g;
        info.name = juce::String (cfg.displayName (g));
        info.mode = cfg.g[(size_t) g].mode;
        if (cfg.isStep (g))
        {
            info.stepPos = cfg.stepIndex (g) + 1;
            info.numSteps = cfg.numSteps();
            if (g == cur)
            {
                const int rep = cfg.repeatCount (g);
                const bool counting = cfg.advance == groups::Advance::Auto && rep > 0;
                info.repeat = counting ? std::min (ctl.repeatsDone() + 1, rep) : ctl.repeatsDone() + 1;
                info.repeatTotal = counting ? rep : 0;
            }
        }
        groupHeaders[g]->setInfo (info);
        groupHeaders[g]->setStatus (g == cur && cfg.inSet (g), g == queued);
    }

    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        const int g = cfg.groupForTrack (t);
        trackRows[t]->setGroupDimmed (cfg.inSet (g) && g != cur);
    }

    if (ctl.changeSerial() != lastGroupSerial)
    {
        lastGroupSerial = ctl.changeSerial();
        onGroupChangedLive();
    }
}

// A change just executed on the audio thread: follow it with the active-track selection when the old group owned it.
void MainComponent::onGroupChangedLive()
{
    auto& ctl = audioEngine.getGroups();
    const int cur = ctl.current();
    if (cur >= 0 && groupsConfig.groupForTrack (activeTrack) == ctl.lastFrom())
    {
        const int first = groupsConfig.firstTrack (cur);
        if (first >= 0)
            setActiveTrack (first);
    }
}

//------------------------------------------------------------------------------
// Switching (pedal actions, menu, keyboard)

void MainComponent::switchToGroup (int group, bool immediate)
{
    auto& ctl = audioEngine.getGroups();
    if (! groupsConfig.inSet (group))
    {
        showNotice (juce::String (groupsConfig.displayName (group)) + " is Free: set it to Exclusive or Step to switch to it");
        return;
    }
    if (group == ctl.current())
    {
        ctl.cancelSwitch();           // already live: drops a pending change away from it
        return;
    }
    if (ctl.queued() == group && ! immediate)
    {
        ctl.cancelSwitch();           // pressing the queued group again cancels it
        return;
    }
    if (! groupHasContentNow (group))
    {
        showNotice (juce::String (groupsConfig.displayName (group)) + " is empty - nothing to switch to");
        return;
    }
    if (otherSetGroupRecording (group))
    {
        showNotice ("Finish recording before switching groups");
        return;
    }
    ctl.requestSwitch (group, immediate ? (int) groups::Timing::Immediate : groups::TIMING_OWN);
    setActiveTrack (groupsConfig.firstTrack (group));
}

void MainComponent::stepGroups (int direction)
{
    auto& ctl = audioEngine.getGroups();
    const int from = ctl.queued() >= 0 && ctl.queued() < groups::MAX_GROUPS ? ctl.queued() : ctl.current();

    groups::TrackViews tv {};
    for (int t = 0; t < NUM_TRACKS; ++t)
        tv[(size_t) t].state = audioEngine.getLoopEngine (t).getState();
    const auto has = groups::contentMask (groupsConfig, tv);
    const auto r = direction > 0 ? groups::nextStep (groupsConfig, from, has) : groups::prevStep (groupsConfig, from, has);

    switch (r.kind)
    {
        case groups::StepKind::Go:
            switchToGroup (r.target, false);
            break;
        case groups::StepKind::StopSequence:
            ctl.requestStop();
            break;
        case groups::StepKind::Stay:
            if (groupsConfig.numSteps() == 0)
                showNotice ("No step groups: set a group's mode to Step on the Groups page");
            break;
    }
}

//------------------------------------------------------------------------------
// Drag a track row onto another group (or the "+ new group" zone)

void MainComponent::moveTrackToGroup (int trackIndex, int group)
{
    auto c = groupsConfig;
    if (group >= groups::MAX_GROUPS)
        group = c.firstUnusedGroup();
    if (group < 0 || ! c.moveTrackSmart (trackIndex, group))
    {
        layoutLanes (true);
        return;
    }
    applyGroupsConfig (c, true);
}

void MainComponent::onTrackDragGesture (int trackIndex, TrackRowComponent::GroupGrip::Phase phase, juce::Point<int> screenPos)
{
    using Phase = TrackRowComponent::GroupGrip::Phase;
    auto& row = *trackRows[trackIndex];
    const auto pt = playContainer.getLocalPoint (nullptr, screenPos);
    auto& animator = juce::Desktop::getInstance().getAnimator();
    const int own = groupsConfig.groupForTrack (trackIndex);

    switch (phase)
    {
        case Phase::Begin:
        {
            animator.cancelAllAnimations (false);
            drag = {};
            drag.active = true;
            drag.track = trackIndex;
            drag.grabDy = pt.y - row.getY();
            drag.canCreateGroup = groupsConfig.firstUnusedGroup() >= 0 && groupsConfig.trackCount (own) > 1;
            row.toFront (false);
            row.setLifted (true);
            if (drag.canCreateGroup)
            {
                groupDropZone.setBounds (computeLaneLayout (lanesRect).newZone);
                groupDropZone.setHot (false);
                groupDropZone.setVisible (true);
                groupDropZone.toFront (false);
            }
            break;
        }
        case Phase::Drag:
        {
            if (! drag.active || drag.track != trackIndex)
                return;
            const int y = juce::jlimit (lanesRect.getY(), juce::jmax (lanesRect.getY(), lanesRect.getBottom() - row.getHeight()),
                                        pt.y - drag.grabDy);
            row.setTopLeftPosition (row.getX(), y);
            if (drag.canCreateGroup)
                groupDropZone.toFront (false);

            const auto L = computeLaneLayout (lanesRect);
            int hover = -1;
            if (drag.canCreateGroup && L.newZone.contains (pt))
                hover = groups::MAX_GROUPS;
            else
                for (int g = 0; g < groups::MAX_GROUPS && hover < 0; ++g)
                    if (groupsConfig.trackCount (g) > 0 && L.block[(size_t) g].contains (pt.withX (L.block[(size_t) g].getX())))
                        hover = g;
            drag.hover = hover;
            for (int g = 0; g < groups::MAX_GROUPS; ++g)
                groupHeaders[g]->setDropHighlight (g == hover && g != own);
            groupDropZone.setHot (hover == groups::MAX_GROUPS);
            break;
        }
        case Phase::End:
        case Phase::Click:
        {
            if (! drag.active)
                return;
            const int target = drag.hover;
            drag = {};
            row.setLifted (false);
            groupDropZone.setVisible (false);
            for (int g = 0; g < groups::MAX_GROUPS; ++g)
                groupHeaders[g]->setDropHighlight (false);
            if (target >= 0 && target != own)
                moveTrackToGroup (trackIndex, target);
            else
                layoutLanes (true);       // glide back to its slot
            break;
        }
    }
}

//------------------------------------------------------------------------------
// Context menus

void MainComponent::openGroupsPage (int group)
{
    groupsPage->selectGroup (group);
    showPage (Page::Groups);
}

void MainComponent::showTrackMenu (int trackIndex)
{
    const auto& cfg = groupsConfig;
    const int own = cfg.groupForTrack (trackIndex);
    auto& le = audioEngine.getLoopEngine (trackIndex);
    auto& ts = audioEngine.getTrackState (trackIndex);

    juce::PopupMenu move;
    for (int g = 0; g < groups::MAX_GROUPS; ++g)
    {
        juce::String label = juce::String (cfg.displayName (g));
        if (cfg.trackCount (g) == 0)
            label += " (empty)";
        move.addItem (100 + g, label, true, g == own);
    }
    if (cfg.firstUnusedGroup() >= 0 && cfg.trackCount (own) > 1)
        move.addItem (110, "New group");

    juce::PopupMenu m;
    m.addSubMenu ("Move to group", move);
    m.addSeparator();
    m.addItem (1, "Clear track", le.getState() != LoopState::Empty);
    m.addItem (2, "Undo layer", ts.undoAvailable.load (std::memory_order_relaxed));
    m.addItem (3, "Redo layer", ts.redoAvailable.load (std::memory_order_relaxed));
    m.addSeparator();
    m.addItem (4, "Track settings...");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> (juce::Desktop::getMousePosition(), juce::Point<int> (juce::Desktop::getMousePosition().x + 1, juce::Desktop::getMousePosition().y + 1))),
                     [safe = juce::Component::SafePointer<MainComponent> (this), trackIndex, own] (int r)
                     {
                         if (safe == nullptr || r == 0) return;
                         if (r >= 100 && r < 110)       safe->moveTrackToGroup (trackIndex, r - 100);
                         else if (r == 110)             safe->moveTrackToGroup (trackIndex, groups::MAX_GROUPS);
                         else if (r == 1)               safe->clearTrack (trackIndex);
                         else if (r == 2)               { safe->setActiveTrack (trackIndex); safe->undoActiveTrack(); }
                         else if (r == 3)               { safe->setActiveTrack (trackIndex); safe->redoActiveTrack(); }
                         else if (r == 4)               safe->openGroupsPage (safe->groupsConfig.groupForTrack (trackIndex));
                         (void) own;
                     });
}

void MainComponent::showGroupMenu (int group)
{
    const auto& cfg = groupsConfig;
    const auto& s = cfg.g[(size_t) group];
    auto& ctl = audioEngine.getGroups();

    juce::PopupMenu mode, timing, outgoing;
    mode.addItem (200, "Free (plays on its own)", true, s.mode == groups::Mode::Free);
    mode.addItem (201, "Exclusive (one group at a time)", true, s.mode == groups::Mode::Exclusive);
    mode.addItem (202, "Step (part of the sequence)", true, s.mode == groups::Mode::Step);

    const bool inSet = s.mode != groups::Mode::Free;
    timing.addItem (210, "Immediately", inSet, s.timing == groups::Timing::Immediate);
    timing.addItem (211, "At loop end", inSet, s.timing == groups::Timing::LoopEnd);
    timing.addItem (212, "On the next bar", inSet, s.timing == groups::Timing::NextBar);

    outgoing.addItem (220, "Cut (quick fade)", inSet, s.outgoing == groups::Outgoing::Cut);
    outgoing.addItem (221, "Fade out", inSet, s.outgoing == groups::Outgoing::FadeOut);
    outgoing.addItem (222, "Let it finish", inSet, s.outgoing == groups::Outgoing::LetFinish);

    juce::PopupMenu m;
    m.addSubMenu ("Mode", mode);
    m.addSubMenu ("Switch timing", timing, inSet);
    m.addSubMenu ("Outgoing", outgoing, inSet);
    m.addSeparator();
    m.addItem (230, "Rename...");
    m.addItem (231, "Switch to this group now", inSet && group != ctl.current() && groupHasContentNow (group));
    m.addItem (232, "Group settings...");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (groupHeaders[group].get()),
                     [safe = juce::Component::SafePointer<MainComponent> (this), group] (int r)
                     {
                         if (safe == nullptr || r == 0) return;
                         auto c = safe->groupsConfig;
                         auto& gs = c.g[(size_t) group];
                         if (r >= 200 && r <= 202)      gs.mode = (groups::Mode) (r - 200);
                         else if (r >= 210 && r <= 212) gs.timing = (groups::Timing) (r - 210);
                         else if (r >= 220 && r <= 222) gs.outgoing = (groups::Outgoing) (r - 220);
                         else if (r == 230)             { safe->renameGroup (group); return; }
                         else if (r == 231)             { safe->switchToGroup (group, true); return; }
                         else if (r == 232)             { safe->openGroupsPage (group); return; }
                         safe->applyGroupsConfig (c, true);
                     });
}

void MainComponent::renameGroup (int group)
{
    auto* w = new juce::AlertWindow ("Rename group",
                                     juce::String ("Name for group ") + juce::String::charToString ((juce::juce_wchar) groups::GroupsConfig::letter (group)),
                                     juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("name", juce::String (groupsConfig.names[(size_t) group]));
    w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true,
                        juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<MainComponent> (this), group, w] (int r)
                        {
                            if (safe == nullptr || r != 1) return;
                            auto c = safe->groupsConfig;
                            c.names[(size_t) group] = w->getTextEditorContents ("name").trim().substring (0, 24).toStdString();
                            safe->applyGroupsConfig (c, true);
                        }),
                        true);
}

//------------------------------------------------------------------------------
// Lane layout: groups stacked top to bottom, each with an optional header and its track rows.

MainComponent::LaneLayout MainComponent::computeLaneLayout (juce::Rectangle<int> area) const
{
    LaneLayout L;
    const auto& cfg = groupsConfig;
    constexpr int headerH = 26, headerPad = 2, rowGap = 6, minRow = 56, zoneH = 40;

    const int used = cfg.numUsedGroups();
    const bool showHeaders = used > 1 || cfg.anyInSet();
    const int headerTotal = showHeaders ? used * (headerH + 2 * headerPad) : 0;
    const int rowH = juce::jmax (minRow, (area.getHeight() - headerTotal - NUM_TRACKS * rowGap) / NUM_TRACKS);

    int y = area.getY();
    for (int g = 0; g < groups::MAX_GROUPS; ++g)
    {
        if (cfg.trackCount (g) == 0)
            continue;
        const int top = y;
        if (showHeaders)
        {
            y += headerPad;
            L.header[(size_t) g] = { area.getX(), y, area.getWidth(), headerH };
            L.headerShown[(size_t) g] = true;
            y += headerH + headerPad;
        }
        for (int t = 0; t < NUM_TRACKS; ++t)
            if (cfg.groupForTrack (t) == g)
            {
                L.row[(size_t) t] = { area.getX(), y, area.getWidth(), rowH };
                y += rowH + rowGap;
            }
        L.block[(size_t) g] = { area.getX(), top, area.getWidth(), y - top };
    }
    L.newZone = { area.getX(), area.getBottom() - zoneH - 4, area.getWidth(), zoneH };
    return L;
}

void MainComponent::layoutLanes (bool animate)
{
    if (lanesRect.isEmpty())
        return;
    const auto L = computeLaneLayout (lanesRect);
    auto& animator = juce::Desktop::getInstance().getAnimator();
    constexpr int ms = 150;
    const bool canAnimate = animate && playContainer.isShowing();

    const auto place = [&] (juce::Component& c, juce::Rectangle<int> target)
    {
        if (c.getBounds() == target)
            return;
        if (canAnimate && c.isVisible())
            animator.animateComponent (&c, target, 1.0f, ms, false, 1.0, 0.0);
        else
        {
            animator.cancelAnimation (&c, false);
            c.setBounds (target);
        }
    };

    for (int t = 0; t < NUM_TRACKS; ++t)
        if (! (drag.active && drag.track == t))
            place (*trackRows[t], L.row[(size_t) t]);

    for (int g = 0; g < groups::MAX_GROUPS; ++g)
    {
        auto& h = *groupHeaders[g];
        if (L.headerShown[(size_t) g])
        {
            if (! h.isVisible())
            {
                animator.cancelAnimation (&h, false);
                h.setBounds (L.header[(size_t) g]);
                h.setVisible (true);
                if (canAnimate)
                {
                    h.setAlpha (0.0f);
                    animator.animateComponent (&h, L.header[(size_t) g], 1.0f, ms, false, 1.0, 0.0);
                }
                else
                    h.setAlpha (1.0f);
            }
            else
                place (h, L.header[(size_t) g]);
        }
        else if (h.isVisible())
        {
            animator.cancelAnimation (&h, false);
            h.setAlpha (1.0f);
            h.setVisible (false);
        }
    }
}

void MainComponent::showNotice (const juce::String& text, double durationMs)
{
    sampleRateNoticeLabel.setText (text, juce::dontSendNotification);
    sampleRateNoticeEndMs = juce::Time::getMillisecondCounterHiRes() + durationMs;
}

//==============================================================================
// Tempo grid / metronome / count-in (M8)

bool MainComponent::tempoLocked()
{
    if (masterLoopLength > 0)
        return true;
    for (int t = 0; t < NUM_TRACKS; ++t)
        if (audioEngine.getLoopEngine (t).getState() != LoopState::Empty)
            return true;
    return false;
}

void MainComponent::applyTempoState (bool persist)
{
    if (drumsOwnTempo())
        tempoState.mode = tempo::Mode::SetTempo;   // the drum clock owns the grid (docs/.../drums-design.md)
    tempoState.sanitise();
    auto& tc = audioEngine.getTempo();
    const bool wasOn = tc.metronomeOn.load (std::memory_order_relaxed);
    tc.metronomeOn.store (tempoState.metronomeOn, std::memory_order_relaxed);
    tc.clickLevel.store (tempoState.clickLevel, std::memory_order_relaxed);
    publishTempoShape (tempoState.metronomeOn && ! wasOn);   // a freshly enabled click starts on beat 1

    if (persist)
        if (auto* settings = audioEngine.getUserSettings())
        {
            settings->setValue ("tempoState", juce::String (tempoState.toJson()));
            settings->saveIfNeeded();
        }
    updateTempoStrip();
}

void MainComponent::publishTempoShape (bool forceRestartClick)
{
    const double sr = audioEngine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
    const auto shape = tempo::makeShape (tempoState, masterLoopLength, masterBars, sr);
    auto& tc = audioEngine.getTempo();
    if (! (shape == publishedShape))
    {
        publishedShape = shape;
        tc.publishShape (shape);
        forceRestartClick = true;
    }
    if (forceRestartClick)
        tc.idleResetSerial.fetch_add (1, std::memory_order_relaxed);
}

void MainComponent::onMasterChanged()
{
    const double sr = audioEngine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
    if (masterLoopLength <= 0)
    {
        masterBars = 0;
    }
    else if (tempoState.mode == tempo::Mode::SetTempo)
    {
        const auto bar = tempo::barSamplesForBpm (tempoState.bpm, tempoState.beatsPerBar, sr);
        masterBars = bar > 0 ? (int) std::max<int64_t> (1, (masterLoopLength + bar / 2) / bar) : 1;
    }
    else
    {
        masterBars = tempo::inferBars (masterLoopLength, tempoState.beatsPerBar, sr);
    }
    publishTempoShape();
    updateTempoStrip();
}

void MainComponent::setBpm (double bpm)
{
    if (tempoLocked())
    {
        showNotice ("Tempo is locked while loops exist - clear all first");
        return;
    }
    if (tempoState.mode != tempo::Mode::SetTempo)
    {
        showNotice ("Switch to SET TEMPO to choose a BPM");
        return;
    }
    tempoState.bpm = tempo::clampBpm (bpm);
    applyTempoState (true);
}

void MainComponent::tapTempoPressed()
{
    // Taps only ever change the tempo before the first loop exists, in Set-tempo mode.
    if (tempoLocked())
    {
        showNotice ("Tap tempo is ignored while loops exist - clear all first");
        tapTempo.reset();
        return;
    }
    if (tempoState.mode != tempo::Mode::SetTempo)
    {
        showNotice ("Switch to SET TEMPO to tap a tempo");
        return;
    }
    const double bpm = tapTempo.tap (juce::Time::getMillisecondCounterHiRes());
    if (bpm > 0.0)
    {
        tempoState.bpm = bpm;
        applyTempoState (true);
    }
}

void MainComponent::changeMode()
{
    if (drumsOwnTempo())
    {
        showNotice ("Drums drive the tempo - choose NO DRUMS on the Drums page for Free mode");
        return;
    }
    if (tempoLocked())
    {
        showNotice ("Tempo mode is locked while loops exist - clear all first");
        return;
    }
    tempoState.mode = tempoState.mode == tempo::Mode::Free ? tempo::Mode::SetTempo : tempo::Mode::Free;
    tapTempo.reset();
    applyTempoState (true);
}

// Free mode: reinterpret the master loop as `bars * up / down` bars (so x2 / /2 change the shown BPM).
void MainComponent::changeBars (int factorUp, int factorDown)
{
    if (masterLoopLength <= 0 || tempoState.mode != tempo::Mode::Free)
        return;
    if ((masterBars * factorUp) % factorDown != 0)
        return;
    const int bars = masterBars * factorUp / factorDown;
    if (bars < 1 || bars > tempo::MAX_BARS)
        return;
    masterBars = bars;
    publishTempoShape();
    updateTempoStrip();
}

void MainComponent::updateTempoStrip()
{
    const double sr = audioEngine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
    TempoStrip::View v;
    v.mode = tempoState.mode;
    v.beatsPerBar = tempoState.beatsPerBar;
    v.countInBars = tempoState.countInBars;
    v.metronomeOn = tempoState.metronomeOn;
    v.clickLevel = tempoState.clickLevel;
    v.locked = tempoLocked();
    v.bars = masterLoopLength > 0 ? masterBars : 0;
    v.bpm = tempoState.mode == tempo::Mode::SetTempo ? tempoState.bpm : publishedShape.bpm (sr);

    const auto pos = audioEngine.getTempo().displayPos.load (std::memory_order_relaxed);
    if (publishedShape.valid() && pos != TempoControl::kNoPos)
    {
        v.posValid = true;
        v.inCountIn = pos < 0;
        // Show the position inside the loop once there is one; the first loop counts up freely.
        const auto p = (masterLoopLength > 0 && pos >= 0) ? pos % masterLoopLength : pos;
        const auto bb = tempo::barBeatAt (publishedShape, p);
        v.bar = bb.bar + 1;
        v.beat = bb.beat;
    }
    tempoStrip.setView (v);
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

    // prepareAudio() resets every LoopEngine and the master clock on ANY device (re)start, so the UI
    // mirror (master length, tempo lock, sections, thumbnails) must reset with it.
    const auto epoch = audioState.prepareEpoch.load (std::memory_order_relaxed);
    const bool restarted = epoch != lastPrepareEpoch;
    lastPrepareEpoch = epoch;
    const bool rateChanged = audioState.sampleRateChanged.exchange (false, std::memory_order_relaxed);

    if (rateChanged || restarted)
    {
        const bool hadLoops = masterLoopLength > 0 || tempoLocked();
        clearAllTracks();
        if (rateChanged)
            showNotice ("Sample rate changed - loops cleared");
        else if (hadLoops)
            showNotice ("Audio device restarted - loops cleared");
    }

    sampleRateNoticeLabel.setVisible (nowMs < sampleRateNoticeEndMs);

    if (sessionController != nullptr && ++sessionTickCounter >= 15)   // ~4 Hz
    {
        sessionTickCounter = 0;
        sessionController->tick();
    }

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
    latencyDisplay.setLatency (displayLatencyMs + toneStrip->getChainLatencyMs(),
                               measuredLatencySamples,
                               latencyMeasureStatus,
                               displaySampleRate);

    // Check CPU and glitch flag
    double cpuUsage = audioEngine.getDeviceManager().getCpuUsage();
    bool glitchFlag = audioState.glitchDetected.exchange (false, std::memory_order_relaxed);
    if (cpuUsage > 0.85 || glitchFlag)
        glitchIndicator.flash();

    // Show/hide "no device" label and meter based on connection
    noDeviceLabel .setVisible (!displayConnected && currentPage == Page::Play);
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

        // A group change ended this track's overdub on the audio thread: refresh its layer view.
        if (ts.overdubEndedByAudio.exchange (false, std::memory_order_acq_rel))
        {
            le.refreshOverdubSnapshot();
            rebuildLayerThumbnails (t);
        }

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

    refreshGroupUi();
    if (drumController != nullptr)
    {
        drumController->tick();
        updateDrumIndicator();
    }
    publishTempoShape();     // follows sample-rate changes; no-op when unchanged
    updateTempoStrip();

    // Update MainButton display state from active track
    auto activeState = audioEngine.getLoopEngine (activeTrack).getState();
    mainButton->setLoopState (activeState);

    // Update control button enabled states based on active track
    auto& activeTs = audioEngine.getTrackState (activeTrack);
    undoButton .setEnabled (activeTs.undoAvailable.load (std::memory_order_relaxed));
    redoButton .setEnabled (activeTs.redoAvailable.load (std::memory_order_relaxed));
    clearButton.setEnabled (activeState != LoopState::Empty);
    stopButton .setEnabled (activeState == LoopState::Playing
                            || activeState == LoopState::Armed
                            || activeState == LoopState::Overdubbing
                            || activeState == LoopState::Stopped);

    updateStatusLine();

    // Trigger repaint for background/title
    repaint();
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (miggy::theme::bgApp);
}

//==============================================================================
void MainComponent::resized()
{
    // NOTE: FlexBox items wrap Components, not other FlexBox objects -- each
    // section below is its own FlexBox, laid out into a rectangle sliced off
    // the content area via removeFromTop/removeFromBottom, rather than nested
    // inside a single outer FlexBox. This is the safe, unambiguous JUCE
    // pattern for composing multiple flex regions in one resized().
    auto window = getLocalBounds();
    sidebar.setBounds (window.removeFromLeft (sidebar.getDesiredWidth()));

    // ---- Top strip (all pages): wordmark + stage status line + glitch LED + FILE
    const bool iconOnly = window.getWidth() < 650; // fluid threshold, spec section 7
    isNarrowWidth = iconOnly;
    auto topStripBounds = window.removeFromTop (52).reduced (8, 4);

    juce::FlexBox topStrip;
    topStrip.flexDirection = juce::FlexBox::Direction::row;
    topStrip.alignItems = juce::FlexBox::AlignItems::center;

    topStrip.items.add (juce::FlexItem (titleLabel).withWidth (iconOnly ? 70.0f : 100.0f).withHeight (24.0f)
                             .withMargin (juce::FlexItem::Margin (0, 12, 0, 0)));
    topStrip.items.add (juce::FlexItem (statusLabel).withFlex (1.0f, 1.0f, 120.0f).withHeight (32.0f)
                             .withMargin (juce::FlexItem::Margin (0, 8, 0, 0)));
    drumIndicator.setVisible (! iconOnly);
    if (! iconOnly)
        topStrip.items.add (juce::FlexItem (drumIndicator).withWidth (196.0f).withHeight (32.0f)
                                 .withMargin (juce::FlexItem::Margin (0, 8, 0, 0)));
    topStrip.items.add (juce::FlexItem (glitchIndicator).withWidth (14.0f).withHeight (14.0f)
                             .withMargin (juce::FlexItem::Margin (0, 8, 0, 0)));
    topStrip.items.add (juce::FlexItem (fileButton).withWidth (iconOnly ? 44.0f : 52.0f).withHeight (22.0f));
    topStrip.performLayout (topStripBounds.toFloat());

    // ---- Content area: either a page or the Play view
    const auto content = window;
    playContainer.setBounds (content);
    for (juce::Component* page : { (juce::Component*) groupsPage.get(), (juce::Component*) songsPage.get(),
                                   (juce::Component*) tonesPage.get(), (juce::Component*) pedalSetupPage.get(),
                                   (juce::Component*) audioPage.get() })
        if (page != nullptr)
            page->setBounds (content);
    if (drumsPage != nullptr)
        drumsPage->setBounds (content);

    // Everything below is laid out in playContainer-local coordinates.
    auto bounds = content.withZeroOrigin();

    // ---- Tone strip: Guitar Rig 7 host, above track 1
    toneStrip->setBounds (bounds.removeFromTop (ToneStrip::preferredHeight).reduced (8, 2));

    // ---- Tempo strip: mode / BPM / tap / metronome / count-in / bar:beat ----
    tempoStrip.setBounds (bounds.removeFromTop (TempoStrip::preferredHeight).reduced (8, 0));

    // ---- Transport row: REC + input/monitor knobs + control buttons + latency ----
    // Height budget: 80px so the 72px-tall GainKnobs (18px label + 18px textbox
    // + ~28px rotary, per GainKnob::resized()) fit after the 8px vertical
    // reduction below.
    auto transportBounds = bounds.removeFromBottom (80).reduced (8, 4);

    juce::FlexBox transport;
    transport.flexDirection = juce::FlexBox::Direction::row;
    transport.alignItems = juce::FlexBox::AlignItems::center;

    const float btnSize = (float) juce::jlimit (44, 60, getHeight() / 12);
    transport.items.add (juce::FlexItem (*mainButton).withWidth (btnSize).withHeight (btnSize)
                             .withMargin (juce::FlexItem::Margin (0, 12, 0, 0)));
    transport.items.add (juce::FlexItem (inputMeter).withWidth (18.0f).withHeight (44.0f)
                             .withMargin (juce::FlexItem::Margin (0, 8, 0, 0)));
    transport.items.add (juce::FlexItem (*inputGainKnob).withWidth (iconOnly ? 40.0f : 64.0f).withHeight (72.0f)
                             .withMargin (juce::FlexItem::Margin (0, 6, 0, 0)));
    transport.items.add (juce::FlexItem (*monitorVolumeKnob).withWidth (iconOnly ? 40.0f : 64.0f).withHeight (72.0f)
                             .withMargin (juce::FlexItem::Margin (0, 12, 0, 0)));
    transport.items.add (juce::FlexItem (undoButton).withWidth (48.0f).withHeight (24.0f)
                             .withMargin (juce::FlexItem::Margin (0, 4, 0, 0)));
    transport.items.add (juce::FlexItem (redoButton).withWidth (48.0f).withHeight (24.0f)
                             .withMargin (juce::FlexItem::Margin (0, 4, 0, 0)));
    transport.items.add (juce::FlexItem (clearButton).withWidth (48.0f).withHeight (24.0f)
                             .withMargin (juce::FlexItem::Margin (0, 4, 0, 0)));
    transport.items.add (juce::FlexItem (stopButton).withWidth (48.0f).withHeight (24.0f)
                             .withMargin (juce::FlexItem::Margin (0, 12, 0, 0)));
    transport.items.add (juce::FlexItem().withFlex (1.0f));
    transport.items.add (juce::FlexItem (latencyDisplay).withWidth (iconOnly ? 90.0f : 140.0f).withHeight (28.0f));

    transport.performLayout (transportBounds.toFloat());

    // ---- 4 track lanes fill whatever's left (always visible, fluid height) ----
    auto laneArea = bounds.reduced (8, 4);

    lanesRect = laneArea;
    layoutLanes (false);

    // "No device" / notice overlays (children of this, in window coordinates)
    const auto overlayArea = laneArea.translated (content.getX(), content.getY());
    noDeviceLabel.setBounds (overlayArea.reduced (8).removeFromTop (overlayArea.getHeight() / 2));
    sampleRateNoticeLabel.setBounds (noDeviceLabel.getBounds().translated (0, 44).withHeight (30));
}

//==============================================================================
// Sessions (M6)

void MainComponent::setupSessions()
{
    SessionController::Host host;
    host.captureUi = [this]
    {
        SessionController::UiState ui;
        ui.masterLoopLength = masterLoopLength;
        ui.masterTrack = masterTrackIndex;
        ui.groups = juce::JSON::parse (juce::String (groupsConfig.toJson()));
        auto* t = new juce::DynamicObject();
        t->setProperty ("state", juce::JSON::parse (juce::String (tempoState.toJson())));
        t->setProperty ("masterBars", masterBars);
        ui.tempo = juce::var (t);
        if (drumController != nullptr && drumController->hasGroove())
            ui.drums = drumController->settings().toVar();
        return ui;
    };
    host.clearAll = [this] { clearAllTracks(); };
    host.resetMixer = [this] { resetMixer(); };
    host.applyLoaded = [this] (const session::SessionModel& m, const std::array<bool, NUM_TRACKS>& installed)
    {
        applyLoadedSession (m, installed);
    };
    host.notice = [this] (const juce::String& s) { showNotice (s); };
    host.stateChanged = [this] { updateWindowTitle(); };
    host.getToneId = [this] { return toneStrip->getActiveToneId(); };
    host.applyToneId = [this] (const juce::String& id) { return toneStrip->switchToToneId (id); };

    sessionController = std::make_unique<SessionController> (audioEngine, std::move (host));

    addAndMakeVisible (fileButton);
    fileButton.onClick = [this] { showFileMenu(); };

   #if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (this);
   #endif
}

void MainComponent::resetMixer()
{
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        auto& ts = audioEngine.getTrackState (t);
        ts.volume.store (1.0f, std::memory_order_relaxed);
        ts.muted.store (false, std::memory_order_relaxed);
        ts.soloed.store (false, std::memory_order_relaxed);
        trackRows[t]->setVolume (1.0f);
        trackRows[t]->setMuted (false);
        trackRows[t]->setSoloed (false);
    }
}

void MainComponent::applyLoadedSession (const session::SessionModel& m, const std::array<bool, NUM_TRACKS>& installed)
{
    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        const auto& tm = m.tracks[(size_t) t];
        auto& ts = audioEngine.getTrackState (t);
        ts.volume.store (tm.volume, std::memory_order_relaxed);
        ts.muted.store (tm.muted, std::memory_order_relaxed);
        ts.soloed.store (tm.soloed, std::memory_order_relaxed);
        trackRows[t]->setVolume (tm.volume);
        trackRows[t]->setMuted (tm.muted);
        trackRows[t]->setSoloed (tm.soloed);
        if (installed[(size_t) t])
            rebuildLayerThumbnails (t);
    }

    masterLoopLength = m.masterLoopLength;
    masterTrackIndex = m.masterLoopLength > 0 ? m.masterTrack : 0;
    audioEngine.setMasterLength (masterLoopLength, masterTrackIndex);

    // Tempo: restore the session's mode/BPM/signature/click, then run the same hooks as a freshly
    // recorded first loop (grid, lock, click follow the loaded master). Old sessions have no tempo
    // object: with a master they are shown in Free mode with an inferred bars-per-loop.
    {
        int savedBars = 0;
        tempo::TempoState ts = tempoState;
        bool haveTempo = false;
        if (m.tempo.isObject())
        {
            haveTempo = tempo::TempoState::fromJson (juce::JSON::toString (m.tempo["state"]).toStdString(), ts);
            savedBars = (int) m.tempo["masterBars"];
        }
        if (haveTempo)
            tempoState = ts;
        else if (masterLoopLength > 0)
            tempoState.mode = tempo::Mode::Free;
        tapTempo.reset();
        applyTempoState (false);
        onMasterChanged();
        if (haveTempo && masterLoopLength > 0 && savedBars >= 1 && savedBars <= tempo::MAX_BARS)
        {
            masterBars = savedBars;
            publishTempoShape();
            updateTempoStrip();
        }
    }

    if (m.drums.isObject() && drumController != nullptr)
    {
        drums::DrumSettings ds;
        if (drums::DrumSettings::fromVar (m.drums, ds))
            drumController->applySettings (ds, false, false);   // the session's tempo stays as loaded
    }

    if (m.groups.isObject())
    {
        groups::GroupsConfig cfg;
        if (groups::GroupsConfig::fromJson (juce::JSON::toString (m.groups).toStdString(), cfg))
            applyGroupsConfig (cfg, false);   // session-scoped: not written to the app settings
    }
    audioEngine.getGroups().setCurrent (defaultCurrentGroup());
    refreshGroupUi();
    updateTrackVisibility();
}

void MainComponent::updateWindowTitle()
{
    if (sessionController == nullptr)
        return;
    const auto title = sessionController->getWindowTitle();
    if (title == lastWindowTitle)
        return;
    lastWindowTitle = title;
    if (auto* top = getTopLevelComponent())
        top->setName (title);
}

void MainComponent::requestQuit()
{
    if (sessionController == nullptr)
    {
        juce::JUCEApplication::getInstance()->quit();
        return;
    }
    sessionController->requestQuit ([] { juce::JUCEApplication::getInstance()->quit(); });
}

//==============================================================================
juce::StringArray MainComponent::getMenuBarNames() { return { "File" }; }

juce::PopupMenu MainComponent::getMenuForIndex (int, const juce::String&)
{
    juce::PopupMenu m;
    const auto cmd = juce::String (juce::CharPointer_UTF8 ("\xe2\x8c\x98"));
    const auto add = [&m] (int id, const juce::String& text, const juce::String& shortcut)
    {
        juce::PopupMenu::Item item (text);
        item.itemID = id;
        item.shortcutKeyDescription = shortcut;
        m.addItem (item);
    };
    add (1, "New Session", cmd + "N");
    add (2, "Open Session...", cmd + "O");
    m.addSeparator();
    add (3, "Save Session", cmd + "S");
    add (4, "Save Session As...", cmd + juce::String (juce::CharPointer_UTF8 ("\xe2\x87\xa7")) + "S");
    return m;
}

void MainComponent::menuItemSelected (int id, int)
{
    if (sessionController == nullptr)
        return;
    switch (id)
    {
        case 1: sessionController->newSession();  break;
        case 2: sessionController->openSession(); break;
        case 3: sessionController->save();        break;
        case 4: sessionController->saveAs();      break;
        default: break;
    }
}

void MainComponent::showFileMenu()
{
    auto menu = getMenuForIndex (0, "File");
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (fileButton),
                        [this] (int id) { if (id != 0) menuItemSelected (id, 0); });
}

//==============================================================================
// Songs, set lists, sidebar (M7)

juce::var MainComponent::parseJsonVar (const std::string& json)
{
    return juce::JSON::parse (juce::String (json));
}

void MainComponent::setupSongs()
{
    auto* settings = audioEngine.getUserSettings();

    // ---- pages
    tonesPage = std::make_unique<TonesPage> (*toneStrip);
    audioPage = std::make_unique<AudioPage> (deviceSelector, bufferSizeSelector, measureLatencyButton);
    pedalSetupPage = std::make_unique<PedalSetupPage> (
        *midiPedalController,
        [this] (const PedalLayout& l) { onPedalPageEdited (l); },
        [this]
        {
            if (const auto* s = songController->getActiveSong())
                songController->setSongPedal (s->id, juce::var());   // onChanged re-syncs the live layout
        });
    pedalSetupPage->setLayout (*midiPedalController->getLayout(), "Editing the default layout", false);

    // ---- controller (host = this)
    songController.reset (new SongController (songLibrary, static_cast<SongHost&> (*this)));
    songsPage = std::make_unique<SongsPage> (*songController, *toneStrip);
    songsPage->onCaptureLayout = [this] (const juce::String& id)
    {
        if (songController->captureLayout (id, parseJsonVar (groupsConfig.toJson()),
                                           parseJsonVar (midiPedalController->getLayout()->toJson())))
        {
            songController->setSongTempo (id, parseJsonVar (tempoState.toJson()));
            showNotice ("Captured the current groups, pedal layout and tempo");
        }
    };

    for (juce::Component* page : { (juce::Component*) groupsPage.get(), (juce::Component*) songsPage.get(),
                                   (juce::Component*) tonesPage.get(), (juce::Component*) pedalSetupPage.get(),
                                   (juce::Component*) audioPage.get() })
        addChildComponent (page);

    toneStrip->onLibraryChanged = [this]
    {
        tonesPage->refresh();
        songsPage->refresh();
        updateStatusLine();
    };

    juce::StringArray problems;
    songController->reload (&problems);
    if (! problems.isEmpty())
        showNotice (juce::String (problems.size()) + " song/set list file(s) skipped (unreadable)", 4000.0);

    // ---- status line + sidebar
    statusLabel.setFont (miggy::theme::labelFont (15.0f, true));
    statusLabel.setColour (juce::Label::textColourId, miggy::theme::fgPrimary);
    statusLabel.setJustificationType (juce::Justification::centredLeft);
    statusLabel.setMinimumHorizontalScale (0.7f);
    addAndMakeVisible (statusLabel);

    addAndMakeVisible (sidebar);
    sidebar.onPageSelected = [this] (Page p) { showPage (p); };
    sidebar.onCollapsedChanged = [this]
    {
        if (auto* st = audioEngine.getUserSettings())
        {
            st->setValue ("sidebarCollapsed", sidebar.isCollapsed());
            st->saveIfNeeded();
        }
        resized();
    };
    if (settings != nullptr)
        sidebar.setCollapsed (settings->getBoolValue ("sidebarCollapsed", false));

    // Overlays above the new siblings
    noDeviceLabel.toFront (false);
    sampleRateNoticeLabel.toFront (false);

    // ---- persistence + refresh on any change
    songController->onChanged = [this]
    {
        if (auto* st = audioEngine.getUserSettings())
        {
            st->setValue ("activeSetListId", songController->getActiveSetListId());
            st->setValue ("activeSongId", songController->getActiveSongId());
            st->saveIfNeeded();
        }
        songsPage->refresh();
        tonesPage->refresh();
        syncPedalLayout();
        updateStatusLine();
    };

    // ---- restore the last set list + song (layouts and tone list only; nothing audible is loaded)
    if (settings != nullptr)
        songController->restore (settings->getValue ("activeSetListId"), settings->getValue ("activeSongId"));
    syncPedalLayout();
    showPage (Page::Play);
    updateStatusLine();
}

void MainComponent::showPage (Page page)
{
    currentPage = page;
    playContainer.setVisible (page == Page::Play);
    groupsPage->setVisible (page == Page::Groups);
    songsPage->setVisible (page == Page::Songs);
    tonesPage->setVisible (page == Page::Tones);
    pedalSetupPage->setVisible (page == Page::PedalSetup);
    audioPage->setVisible (page == Page::Audio);
    drumsPage->setVisible (page == Page::Drums);
    sidebar.setCurrentPage (page);

    // The R-key record gesture must not fire while typing/browsing on another page.
    if (page == Page::Play)
    {
        addKeyListener (mainButton.get());
        if (isShowing())
            grabKeyboardFocus();
    }
    else
        removeKeyListener (mainButton.get());

    resized();
}

void MainComponent::updateStatusLine()
{
    if (songController == nullptr)
        return;
    const auto dot = juce::String (juce::CharPointer_UTF8 (" \xc2\xb7 "));
    const auto* song = songController->getActiveSong();
    auto text = song != nullptr ? "Song: " + song->name : juce::String ("No song selected");
    text += dot + toneStrip->getToneText();
    const auto pos = songController->positionText();
    if (pos.isNotEmpty())
        text += dot + "Set " + pos;
    if (text != lastStatusText)
    {
        lastStatusText = text;
        statusLabel.setText (text, juce::dontSendNotification);
    }
}

//------------------------------------------------------------------------------
// Pedal layout: default (settings) vs the active song's override

PedalLayout MainComponent::desiredPedalLayout() const
{
    if (songController != nullptr)
        if (auto o = validPedalOverride (songController->getActiveSong()))
            return *o;
    return defaultPedalLayout;
}

std::optional<PedalLayout> MainComponent::validPedalOverride (const songs::Song* s)
{
    if (s == nullptr || ! s->hasPedalOverride())
        return std::nullopt;
    return PedalLayout::fromJson (juce::JSON::toString (s->pedal).toStdString());
}

void MainComponent::syncPedalLayout()
{
    if (pedalEditInProgress || pedalSetupPage == nullptr || songController == nullptr)
        return;

    const auto desired = desiredPedalLayout();
    if (! (desired == *midiPedalController->getLayout()))
    {
        midiPedalController->setLayout (std::make_shared<const PedalLayout> (desired));
        pedalSetupPage->setLayout (desired, {}, false);
    }

    const auto* song = songController->getActiveSong();
    const bool overridden = validPedalOverride (song).has_value();
    pedalSetupPage->setEditingInfo (overridden ? "Editing the layout of song \"" + song->name + "\""
                                               : juce::String ("Editing the default layout"),
                                    overridden);
}

void MainComponent::onPedalPageEdited (const PedalLayout& layout)
{
    pedalEditInProgress = true;
    const auto* song = songController->getActiveSong();
    if (validPedalOverride (song).has_value())
    {
        const auto id = song->id;
        midiPedalController->setLayout (std::make_shared<const PedalLayout> (layout));
        songController->setSongPedal (id, parseJsonVar (layout.toJson()));
    }
    else
        applyPedalLayout (layout);
    pedalEditInProgress = false;
}

//------------------------------------------------------------------------------
// SongHost

bool MainComponent::hasLoops() const
{
    if (masterLoopLength > 0)
        return true;
    for (int t = 0; t < NUM_TRACKS; ++t)
        if (const_cast<AudioEngine&> (audioEngine).getLoopEngine (t).getState() != LoopState::Empty)
            return true;
    return false;
}

void MainComponent::applyToneList (const std::vector<juce::String>& ids, bool applyFirst)
{
    toneStrip->setActiveToneList (ids, applyFirst);
}

void MainComponent::applyGroups (const juce::var& v)
{
    auto cfg = groups::GroupsConfig::makeDefault();
    if (v.isObject())
    {
        groups::GroupsConfig parsed;
        if (groups::GroupsConfig::fromJson (juce::JSON::toString (v).toStdString(), parsed))
            cfg = parsed;
        else
            showNotice ("The song's group config is invalid - using the default");
    }
    applyGroupsConfig (cfg, false);   // per-song config: must not overwrite the global setting
}

void MainComponent::applyPedal (const juce::var&)
{
    if (const auto* s = songController->getActiveSong(); s != nullptr && s->hasPedalOverride() && ! validPedalOverride (s))
        showNotice ("The song's pedal layout is unreadable - using the default layout");
    syncPedalLayout();   // the controller has already made the song active; this picks override vs default
}

void MainComponent::applyTempo (const juce::var& v)
{
    // A song without tempo leaves the current tempo alone. SongController clears loops BEFORE applying,
    // so the tempo lock only matters for restore-at-launch / a stale call: skip rather than fight it.
    songSuppliedTempo = v.isObject();
    if (! v.isObject())
        return;
    tempo::TempoState parsed;
    if (! tempo::TempoState::fromJson (juce::JSON::toString (v).toStdString(), parsed))
    {
        showNotice ("The song's tempo is invalid - keeping the current tempo");
        return;
    }
    if (tempoLocked())
    {
        showNotice ("Tempo not applied: loops exist");
        return;
    }
    tempoState = parsed;
    applyTempoState (true);
}

//==============================================================================
// Drums (M14)

void MainComponent::setupDrums()
{
    drumController = std::make_unique<drums::DrumController> (audioEngine, static_cast<drums::DrumHost&> (*this),
                                                              audioEngine.getUserSettings());
    drumsPage = std::make_unique<DrumsPage> (*drumController);
    addChildComponent (*drumsPage);

    drumController->onChanged = [this]
    {
        if (drumsPage != nullptr)
            drumsPage->refresh();
        updateDrumIndicator();
    };
    drumController->onEdited = [this] (const drums::DrumSettings& s) { onDrumsEdited (s); };

    drumIndicator.onToggle = [this] { drumController->toggleStartStop(); };
    drumIndicator.onFill = [this] { drumController->playFill(); };
    drumIndicator.onOpenPage = [this] { showPage (Page::Drums); };
    addAndMakeVisible (drumIndicator);
    updateDrumIndicator();
}

void MainComponent::updateDrumIndicator()
{
    if (drumController == nullptr)
        return;
    DrumIndicator::View v;
    v.hasGroove = drumController->hasGroove();
    v.running = drumController->isRunning();
    v.armed = drumController->isArmed();
    v.fillPlaying = drumController->isFillPlaying();
    if (const auto* info = drumController->library().findInfo (drumController->settings().grooveId))
        v.name = info->name;
    drumIndicator.set (v);
}

void MainComponent::onDrumsEdited (const drums::DrumSettings& s)
{
    // Edits belong to the active song; without a song they are the app default (preferences only: kit, level, ...).
    if (songController != nullptr)
        if (const auto* song = songController->getActiveSong())
            songController->setSongDrums (song->id, s.hasGroove() ? s.toVar() : juce::var());
    if (auto* settings = audioEngine.getUserSettings())
    {
        settings->setValue ("drumSettings", juce::JSON::toString (s.toVar(), true));
        settings->saveIfNeeded();
    }
}

void MainComponent::applyDrums (const juce::var& v)
{
    if (drumController == nullptr)
        return;
    drums::DrumSettings ds;
    if (drums::DrumSettings::fromVar (v, ds) && ds.hasGroove())
    {
        drumController->applySettings (ds, false, ! songSuppliedTempo);
    }
    else
    {
        auto cleared = drumController->settings();   // keep the user's kit / level preferences
        cleared.grooveId = {};
        drumController->applySettings (cleared, false);
    }
}

void MainComponent::setDrumTempo (double bpm, int beatsPerBar)
{
    tempoState.mode = tempo::Mode::SetTempo;
    if (bpm > 0.0)
        tempoState.bpm = tempo::clampBpm (bpm);
    tempoState.beatsPerBar = juce::jlimit (tempo::MIN_BEATS_PER_BAR, tempo::MAX_BEATS_PER_BAR, beatsPerBar);
    tapTempo.reset();
    applyTempoState (true);
}

void MainComponent::confirmClearLoops (const juce::String& songName, std::function<void (bool)> answer)
{
    juce::AlertWindow::showAsync (
        juce::MessageBoxOptions::makeOptionsOkCancel (juce::MessageBoxIconType::WarningIcon, "Switch song",
                                                      "Clear loops and switch to \"" + songName + "\"?",
                                                      "Clear and switch", "Cancel"),
        [cb = std::move (answer)] (int result) { cb (result == 1); });
}
