// GigController -- the "app side" of a virtual gig: everything MainComponent does on the message thread
// between a pedal/keyboard event and the LoopEngine / AudioEngine calls, minus the widgets.
//
// ============================  KEEP IN SYNC WITH Source/MainComponent.cpp  ============================
// MainComponent mixes this logic with ~40 UI widgets (thumbnails, labels, FlexBox layout), so it could not be
// extracted without a large, risky refactor. This class is a line-for-line mirror of the decision logic of:
//   handleMainButtonTap(int), clearTrack (+ ClearUndo / undoClearTrack), clearAllTracks, undo/redoActiveTrack, onPedalAction,
//   pedalTrackCycle / pedalTrackStop / pedalStopAll / pedalResumeAll, keyPressed (space), the group
//   helpers (applyGroupsConfig, switchToGroup, stepGroups, trackMayPlayNow, otherSetGroupRecording),
//   the tempo helpers (publishTempoShape, onMasterChanged, applyTempoState) and the functional part of
//   timerCallback (prepareEpoch reset, overdubEndedByAudio, publishTempoShape).
// Drums: onPedalAction DrumsStartStop / DrumsFill (DrumController::toggleStartStop / playFill, as engine control
//   requests), applyTempoState's "the drum clock owns the grid" forcing (drumsOwnTempo), and applyLoadedSession's drums
//   handling (resolveDrums; a changed/removed groove stops the drums; fillEvery pushed to the engine).
// NOT mirrored (UI only): thumbnails, track names/visibility, onGroupChangedLive (active-track follow), the Space-vs-
//   settings persistence, tap-tempo (covered by TempoTests), and the groups UI refresh. The groove LIBRARY is not
//   mirrored either: selectGroove() publishes a Groove object directly.
// If you change any of those in MainComponent, change the mirror here too (CODEMAP.md section "Virtual gig").
// Everything the mirror CALLS (LoopEngine, AudioEngine, GroupControl, TempoControl, PedalGestureRecognizer,
// PedalLayout, PedalDoubleTapPlan, ToneSwitcher, SongController) is the real code.
// =======================================================================================================
#pragma once

#include "../../Source/Audio/AudioEngine.h"
#include "../../Source/Audio/ClearUndo.h"
#include "../../Source/Midi/PedalConfig.h"
#include "../../Source/Midi/PedalDoubleTapPlan.h"
#include "../../Source/Midi/PedalGestureRecognizer.h"
#include "../../Source/Midi/PedalLayout.h"
#include "../../Source/Session/SessionModel.h"
#include "../../Source/Songs/SongApply.h"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gig
{
class GigController
{
public:
    static constexpr int N = AudioEngine::NUM_TRACKS;

    explicit GigController (AudioEngine& e) : eng (e)
    {
        lastPrepareEpoch = eng.getAudioState().prepareEpoch.load (std::memory_order_relaxed);
        defaultLayout = PedalLayout::makeDefault();
        for (int i = 0; i < PedalLayout::MAX_BUTTONS; ++i)
        {
            recognizers[(size_t) i] = std::make_unique<PedalGestureRecognizer> (PedalConfig::HOLD_THRESHOLD_MS,
                                                                                 PedalConfig::DOUBLE_TAP_WINDOW_MS);
            recognizers[(size_t) i]->setGestureCallback ([this, i] (PedalGesture g) { resolveGesture (i, g); });
        }
        groupsConfig = groups::GroupsConfig::makeDefault();
        eng.getGroups().publish (groupsConfig);
        eng.getGroups().setCurrent (-1);
    }

    //==========================================================================
    // Hooks the rig installs
    std::function<double()> nowMs = [] { return 0.0; };            // simulated clock
    std::function<void (int)> touch = [] (int) {};                  // "a message-thread op changed track t"
    std::function<void()> onNextTone, onPrevTone, onFirstTone;      // tone switching lives in the rig (needs the pump)
    std::function<void (int)> onStepSong;                           // +1 / -1
    std::function<void (const std::string&)> log = [] (const std::string&) {};   // action trail for failure messages

    //==========================================================================
    // State mirrored from MainComponent
    int64_t masterLoopLength = 0;
    int masterTrackIndex = 0;
    int masterBars = 0;
    int activeTrack = 0;
    unsigned loopEpochCounter = 0;
    tempo::TempoState tempoState;
    bool drumsHaveGroove = false;          ///< mirror of MainComponent::drumsOwnTempo()
    drums::DrumSettings drumSettings;      ///< the song's drum settings (start mode, count-in only)
    tempo::GridShape publishedShape;
    groups::GroupsConfig groupsConfig;
    bool lastPressWasQueueOnly = false;
    int exclusiveHintGroup = -1;           ///< mirror of MainComponent::exclusiveHintGroup (the Free group the "make it Exclusive too?" hint is about)
    std::array<bool, 4> lastTapQueuedGroup {};
    PedalLayout defaultLayout;
    std::vector<std::string> notices;

    //==========================================================================
    // ---- handleMainButtonTap -------------------------------------------------
    void handleMainButtonTap (int trackIndex)
    {
        auto& le = eng.getLoopEngine (trackIndex);
        auto state = le.getState();
        touch (trackIndex);
        log ("tap track " + std::to_string (trackIndex + 1) + " (was " + stateName (state) + ")");

        int queueGroupAfter = -1;
        bool instantRecordSwitch = false, reanchorGrid = false;
        lastPressWasQueueOnly = false;
        {
            auto& ctl = eng.getGroups();
            const int grp = groupsConfig.groupForTrack (trackIndex);
            const auto plan = groups::planPress (groupsConfig, trackIndex, state, ctl.current(), ctl.queued(),
                                                 otherSetGroupRecording (grp));
            switch (plan)
            {
                case groups::PressPlan::Proceed: break;
                case groups::PressPlan::HandoffThenProceed:
                    handOffRecordingTracks (grp);
                    [[fallthrough]];
                case groups::PressPlan::QueueThenProceed:
                    queueGroupAfter = grp;
                    if (masterLoopLength > 0 && groupsConfig.g[(size_t) grp].instantRecord)
                    {
                        instantRecordSwitch = true;
                        groups::TrackStates ts {};
                        for (int t = 0; t < N; ++t)
                            ts[(size_t) t] = eng.getLoopEngine (t).getState();
                        reanchorGrid = groups::recordMayReanchor (groupsConfig, trackIndex, ts);
                    }
                    break;
                case groups::PressPlan::QueueOnly:
                    if (! groupHasContentNow (grp)) return;
                    ctl.requestSwitch (grp);
                    lastPressWasQueueOnly = true;
                    return;
                case groups::PressPlan::CancelQueueThenProceed: ctl.cancelSwitch(); break;
                case groups::PressPlan::CancelQueueOnly: ctl.cancelSwitch(); return;
                case groups::PressPlan::Refuse: showNotice ("Finish recording before switching groups"); return;
            }
        }

        if (state == LoopState::Empty)
        {
            if (masterLoopLength > 0)
            {
                if (instantRecordSwitch)
                    le.armRecordingInstant (masterLoopLength, reanchorGrid);
                else
                    le.armRecordingAtBoundary (masterLoopLength);
            }
            else
            {
                // mirror of MainComponent::handleMainButtonTap (drums, M14)
                const bool setMode = tempoState.mode == tempo::Mode::SetTempo;
                const bool drumsMayDrive = setMode && drumsHaveGroove;
                if (setMode && (tempoState.countInBars > 0 || drumsMayDrive))
                {
                    for (int t = 0; t < N; ++t)
                    {
                        const auto other = eng.getLoopEngine (t).getState();
                        if (other == LoopState::Armed || other == LoopState::Recording)
                        {
                            showNotice ("Finish the current count-in / recording first");
                            return;
                        }
                    }
                }
                drums::RecordPlan plan;
                if (drumsMayDrive)
                {
                    publishTempoShape();
                    plan = drums::planFirstLoop (eng.getDrums().control(), drumSettings.start, drumSettings.countInOnly,
                                                 eng.getDrums().control().running.load(), tempoState.countInBars);
                }
                const int countInBars = setMode ? (plan.countInBars >= 0 ? plan.countInBars : tempoState.countInBars) : 0;
                if (setMode && countInBars > 0)
                {
                    publishTempoShape();
                    le.armRecordingForCountIn();
                    eng.getTempo().requestCountIn (trackIndex, countInBars);
                }
                else
                {
                    le.startRecording();
                }
            }
        }
        else if (state == LoopState::Armed)
        {
            if (! le.cancelArm())
                handleMainButtonTap (trackIndex);
            else
                eng.getDrums().control().requestCancelArm();
        }
        else if (state == LoopState::Recording)
        {
            closeRecording (trackIndex, false);
        }
        else if (state == LoopState::Playing)
        {
            le.startOverdub();
        }
        else if (state == LoopState::Overdubbing)
        {
            le.stopOverdub();
        }
        else if (state == LoopState::Stopped)
        {
            le.resume();
        }

        if (queueGroupAfter >= 0)
        {
            const auto now = le.getState();
            if (now == LoopState::Armed || now == LoopState::Recording)
                eng.getGroups().requestSwitch (queueGroupAfter, instantRecordSwitch    ? groups::TIMING_RECORD_NOW
                                                                : masterLoopLength > 0 ? groups::TIMING_MASTER_BOUNDARY
                                                                                       : (int) groups::Timing::Immediate);
        }
    }

    void closeRecording (int trackIndex, bool nearest)
    {
        auto& le = eng.getLoopEngine (trackIndex);
        if (masterLoopLength == 0)
        {
            const bool onGrid = tempoState.mode == tempo::Mode::SetTempo && publishedShape.valid();
            if (onGrid)
                le.stopRecordingToGrid (publishedShape.barSamples(), tempo::MAX_BARS);
            else
                le.stopRecordingAndPlay (false);   // AUD-L6: master length is published BEFORE the (allocating) snapshot
            masterLoopLength = le.getLoopLengthSamples();
            masterTrackIndex = trackIndex;
            eng.setMasterLength (masterLoopLength, trackIndex);
            onMasterChanged();
            le.captureSnapshotAfterGridStop();
        }
        else
        {
            le.stopRecordingQuantized (masterLoopLength, std::numeric_limits<int>::max(), nearest);
        }
    }

    /** F3 (mirror of MainComponent::handOffRecordingTracks) */
    void handOffRecordingTracks (int targetGroup)
    {
        for (int t = 0; t < N; ++t)
        {
            const int g = groupsConfig.groupForTrack (t);
            if (g == targetGroup || ! groupsConfig.inSet (g))
                continue;
            auto& other = eng.getLoopEngine (t);
            if (other.getState() == LoopState::Recording)
                closeRecording (t, true);
            else if (other.getState() == LoopState::Overdubbing)
                other.stopOverdub();
        }
    }

    //==========================================================================
    // ---- tracks ---------------------------------------------------------------
    void setActiveTrack (int index) { activeTrack = juce::jlimit (0, N - 1, index); }

    void clearTrack (int trackIndex)
    {
        log ("clear track " + std::to_string (trackIndex + 1));
        touch (trackIndex);
        clearUndo.clearAndKeep (eng.getLoopEngine (trackIndex), trackIndex, masterLoopLength, masterTrackIndex,
                                nowMs(), clearUndoContext());   // APP-M8
        eng.getDrums().control().requestCancelArm();
        bool anyTrackHasContent = false;
        for (int t = 0; t < N; ++t)
            if (eng.getLoopEngine (t).getState() != LoopState::Empty)
                anyTrackHasContent = true;
        if (! anyTrackHasContent)
        {
            ++loopEpochCounter;
            masterLoopLength = 0;
            masterTrackIndex = 0;
            eng.setMasterLength (0, 0);
            onMasterChanged();
        }
    }

    ClearUndo clearUndo;   ///< APP-M8: mirror of MainComponent::clearUndo

    int64_t clearUndoContext() { return ClearUndo::contextKey (eng.getGroups().current(), tempoState.toJson(), ""); }
    bool anyTrackBusy()
    {
        for (int t = 0; t < N; ++t)
        {
            const auto st = eng.getLoopEngine (t).getState();
            if (st == LoopState::Armed || st == LoopState::Recording || st == LoopState::Overdubbing)
                return true;
        }
        return false;
    }

    /** mirror of MainComponent::undoClearTrack */
    bool undoClearTrack()
    {
        if (! clearUndo.refresh (nowMs(), clearUndoContext(), anyTrackBusy()))
            return false;
        const int t = clearUndo.track();
        const auto savedMaster = clearUndo.masterLength();
        const auto savedMasterTrack = clearUndo.masterTrack();
        if (! clearUndo.restore (eng.getLoopEngine (t), nowMs(), clearUndoContext(), anyTrackBusy()))
            return false;
        touch (t);
        if (masterLoopLength <= 0 && savedMaster > 0)
        {
            ++loopEpochCounter;
            masterLoopLength = savedMaster;
            masterTrackIndex = savedMasterTrack;
            eng.setMasterLength (masterLoopLength, masterTrackIndex);
            onMasterChanged();
        }
        setActiveTrack (t);
        return true;
    }

    void clearAllTracks()
    {
        clearUndo.discard();
        log ("clear all");
        eng.getDrums().control().requestCancelArm();
        for (int t = 0; t < N; ++t)
        {
            touch (t);
            eng.getLoopEngine (t).clear();
        }
        ++loopEpochCounter;
        masterLoopLength = 0;
        masterTrackIndex = 0;
        eng.setMasterLength (0, 0);
        onMasterChanged();
        eng.getGroups().setCurrent (defaultCurrentGroup());
    }

    void undoActiveTrack()
    {
        auto& le = eng.getLoopEngine (activeTrack);
        if (! le.getTrackState().undoAvailable.load (std::memory_order_relaxed))
        {
            undoClearTrack();
            return;
        }
        touch (activeTrack);
        log ("undo track " + std::to_string (activeTrack + 1));
        le.undoOverdub();
    }

    void redoActiveTrack()
    {
        auto& le = eng.getLoopEngine (activeTrack);
        if (! le.getTrackState().redoAvailable.load (std::memory_order_relaxed))
            return;
        touch (activeTrack);
        log ("redo track " + std::to_string (activeTrack + 1));
        le.redoOverdub();
    }

    /** Space bar: master transport (keyPressed). */
    void spaceBar()
    {
        log ("space bar");
        for (int t = 0; t < N; ++t)
        {
            auto& le = eng.getLoopEngine (t);
            auto state = le.getState();
            touch (t);
            if (state == LoopState::Playing || state == LoopState::Overdubbing)
            {
                le.stop();
            }
            else if (state == LoopState::Stopped && trackMayPlayNow (t))
            {
                le.resume();
            }
            else if (state == LoopState::Armed)
                le.cancelArm();
        }
    }

    //==========================================================================
    // ---- pedal ------------------------------------------------------------------
    /** Raw footswitch events at the simulated time (what MidiPedalController::handleButtonEvent does). */
    void pedalPress (int button)
    {
        physicallyDown[(size_t) button] = true;
        recognizers[(size_t) button]->onPress ((int64_t) nowMs());
    }
    void pedalRelease (int button)
    {
        physicallyDown[(size_t) button] = false;
        recognizers[(size_t) button]->onRelease ((int64_t) nowMs());
    }
    /** MidiPedalController::timerCallback (100 Hz): lets a held press resolve to Hold. */
    void pedalPoll()
    {
        for (size_t i = 0; i < recognizers.size(); ++i)
            recognizers[i]->poll ((int64_t) nowMs(), physicallyDown[i]);
    }

    void resolveGesture (int i, PedalGesture gesture)
    {
        if (i >= defaultLayout.numButtons())
            return;
        const auto& button = defaultLayout.button (i);
        auto action = button.actionFor (gesture);
        if (gesture == PedalGesture::DoubleTap && action.id == PedalActionId::None)
        {
            gesture = PedalGesture::Tap;
            action = button.actionFor (gesture);
        }
        if (action.id != PedalActionId::None)
            onPedalAction (action, gesture, i);
    }

    void onPedalAction (const PedalActionRef& action, PedalGesture gesture, int buttonIndex)
    {
        if (action.takesTrack() && ! juce::isPositiveAndBelow (action.track, N))
            return;
        if (! action.takesTrack())
            for (auto& c : lastPedalCycle) c.button = -1;

        switch (action.id)
        {
            case PedalActionId::None: break;
            case PedalActionId::TrackCycle: pedalTrackCycle (action.track, buttonIndex); break;
            case PedalActionId::TrackStop: pedalTrackStop (action.track, gesture, buttonIndex); break;
            case PedalActionId::TrackClear:
                lastPedalCycle[(size_t) action.track].button = -1;
                setActiveTrack (action.track);
                clearTrack (action.track);
                break;
            case PedalActionId::Undo: undoActiveTrack(); break;
            case PedalActionId::Redo: redoActiveTrack(); break;
            case PedalActionId::StopAll: pedalStopAll(); break;
            case PedalActionId::ResumeAll: pedalResumeAll(); break;
            case PedalActionId::SelectNextTrack: setActiveTrack ((activeTrack + 1) % N); break;
            case PedalActionId::SelectPrevTrack: setActiveTrack ((activeTrack + N - 1) % N); break;
            case PedalActionId::NextTone:  if (onNextTone)  onNextTone();  break;
            case PedalActionId::PrevTone:  if (onPrevTone)  onPrevTone();  break;
            case PedalActionId::FirstTone: if (onFirstTone) onFirstTone(); break;
            case PedalActionId::SwitchGroup: switchToGroup (action.track, gesture == PedalGesture::DoubleTap); break;
            case PedalActionId::NextStep: stepGroups (+1); break;
            case PedalActionId::PrevStep: stepGroups (-1); break;
            case PedalActionId::NextSong: if (onStepSong) onStepSong (+1); break;
            case PedalActionId::PrevSong: if (onStepSong) onStepSong (-1); break;
            case PedalActionId::DrumsStartStop: drumsToggleStartStop(); break;
            case PedalActionId::DrumsFill:      drumsPlayFill(); break;
            case PedalActionId::TapTempo: break;   // tap tempo is covered by TempoTests
        }
    }

    void pedalTrackCycle (int trackIndex, int buttonIndex)
    {
        stateBeforeLastPedalTap[(size_t) trackIndex] = eng.getLoopEngine (trackIndex).getState();
        lastPedalCycle[(size_t) trackIndex] = { buttonIndex, nowMs() };
        setActiveTrack (trackIndex);
        handleMainButtonTap (trackIndex);
        lastTapQueuedGroup[(size_t) trackIndex] = lastPressWasQueueOnly;
    }

    void pedalTrackStop (int trackIndex, PedalGesture gesture, int buttonIndex)
    {
        setActiveTrack (trackIndex);
        auto& le = eng.getLoopEngine (trackIndex);
        auto live = le.getState();
        touch (trackIndex);

        log (std::string (gesture == PedalGesture::DoubleTap ? "double-tap stop" : "stop") + " track " + std::to_string (trackIndex + 1));
        const auto last = lastPedalCycle[(size_t) trackIndex];
        const bool revertsFirstTap = gesture == PedalGesture::DoubleTap
                                  && last.button == buttonIndex
                                  && nowMs() - last.timeMs <= (double) PedalConfig::DOUBLE_TAP_WINDOW_MS + 150.0;
        lastPedalCycle[(size_t) trackIndex].button = -1;

        if (revertsFirstTap && lastTapQueuedGroup[(size_t) trackIndex])
        {
            lastTapQueuedGroup[(size_t) trackIndex] = false;
            const int grp = groupsConfig.groupForTrack (trackIndex);
            auto& ctl = eng.getGroups();
            if (ctl.queued() == grp)
                ctl.requestSwitch (grp, (int) groups::Timing::Immediate);
            return;
        }
        lastTapQueuedGroup[(size_t) trackIndex] = false;


        if (revertsFirstTap && eng.getGroups().queued() >= 0
            && eng.getGroups().queued() == groupsConfig.groupForTrack (trackIndex))
            eng.getGroups().cancelSwitch();

        if (! revertsFirstTap)
        {
            if (live == LoopState::Playing || live == LoopState::Overdubbing)
            {
                le.stop();
            }
            return;
        }

        const auto plan = PedalDoubleTapPlan::forStateBeforeFirstTap (stateBeforeLastPedalTap[(size_t) trackIndex]);

        if (plan.revert == PedalDoubleTapPlan::Revert::CancelRecording
            && (live == LoopState::Recording || live == LoopState::Armed))
        {
            clearTrack (trackIndex);
            return;
        }

        if (plan.revert == PedalDoubleTapPlan::Revert::CancelOverdub && live == LoopState::Overdubbing)
        {
            le.cancelOverdub();
            live = le.getState();
        }

        if (plan.stopAfter && (live == LoopState::Playing || live == LoopState::Overdubbing
                               || live == LoopState::Stopped))
        {
            le.stop();
        }
    }

    void pedalStopAll()
    {
        for (int t = 0; t < N; ++t)
        {
            auto& le = eng.getLoopEngine (t);
            const auto s = le.getState();
            if (s == LoopState::Playing || s == LoopState::Overdubbing)
            {
                touch (t);
                le.stop();
            }
        }
    }

    void pedalResumeAll()
    {
        for (int t = 0; t < N; ++t)
        {
            auto& le = eng.getLoopEngine (t);
            if (le.getState() == LoopState::Stopped && trackMayPlayNow (t))
            {
                touch (t);
                le.resume();
            }
        }
    }

    //==========================================================================
    // ---- groups -----------------------------------------------------------------
    int defaultCurrentGroup()
    {
        int firstUsed = -1;
        for (int g = 0; g < groups::MAX_GROUPS; ++g)
        {
            if (! groupsConfig.inSet (g) || groupsConfig.trackCount (g) == 0)
                continue;
            if (firstUsed < 0)
                firstUsed = g;
            if (groupHasContentNow (g))
                return g;
        }
        return firstUsed;
    }

    bool groupHasContentNow (int group)
    {
        for (int t = 0; t < N; ++t)
            if (groupsConfig.groupForTrack (t) == group && eng.getLoopEngine (t).getState() != LoopState::Empty)
                return true;
        return false;
    }

    void applyGroupsConfig (const groups::GroupsConfig& in)
    {
        auto l = in;
        l.normalise();
        const auto old = groupsConfig;
        auto& ctl = eng.getGroups();
        groupsConfig = l;
        {
            const int hint = groups::freeSiblingHint (l);
            if (hint < 0) exclusiveHintGroup = -1;
            else if (hint != groups::freeSiblingHint (old)) exclusiveHintGroup = hint;
        }

        bool reset = old.groupOf != l.groupOf;
        for (int g = 0; g < groups::MAX_GROUPS; ++g)
            reset = reset || old.g[(size_t) g].mode != l.g[(size_t) g].mode;

        std::array<int, groups::MAX_GROUPS> remap {};
        for (int g = 0; g < groups::MAX_GROUPS; ++g)
        {
            const int t0 = old.firstTrack (g);
            remap[(size_t) g] = t0 >= 0 ? l.groupForTrack (t0) : -1;
        }
        int fallback = -1;
        for (int t = 0; t < N && fallback < 0; ++t)
        {
            const auto st = eng.getLoopEngine (t).getState();
            if ((st == LoopState::Playing || st == LoopState::Overdubbing || st == LoopState::Recording)
                && l.inSet (l.groupForTrack (t)))
                fallback = l.groupForTrack (t);
        }
        if (fallback < 0)
            fallback = defaultCurrentGroup();

        // (the gig always has a running audio thread: the hand-over goes through GroupControl::applyConfig)
        ctl.applyConfig (l, remap, fallback, reset);
    }

    bool trackMayPlayNow (int trackIndex)
    {
        const int g = groupsConfig.groupForTrack (trackIndex);
        return ! groupsConfig.inSet (g) || g == eng.getGroups().current();
    }

    bool otherSetGroupRecording (int targetGroup)
    {
        for (int t = 0; t < N; ++t)
        {
            const int g = groupsConfig.groupForTrack (t);
            if (g != targetGroup && groupsConfig.inSet (g) && eng.getLoopEngine (t).getState() == LoopState::Recording)
                return true;
        }
        return false;
    }

    void switchToGroup (int group, bool immediate)
    {
        auto& ctl = eng.getGroups();
        if (! groupsConfig.inSet (group))
        {
            showNotice ("group is Free");
            return;
        }
        if (group == ctl.current())
        {
            ctl.cancelSwitch();
            return;
        }
        if (ctl.queued() == group && ! immediate)
        {
            ctl.cancelSwitch();
            return;
        }
        if (! groupHasContentNow (group))
        {
            showNotice ("group is empty");
            return;
        }
        if (otherSetGroupRecording (group))
        {
            showNotice ("Finish recording before switching groups");
            return;
        }
        log ("queue switch to group " + std::to_string (group + 1) + (immediate ? " (immediate)" : ""));
        ctl.requestSwitch (group, immediate ? (int) groups::Timing::Immediate : groups::TIMING_OWN);
        setActiveTrack (groupsConfig.firstTrack (group));
    }

    void stepGroups (int direction)
    {
        auto& ctl = eng.getGroups();
        const int from = ctl.queued() >= 0 && ctl.queued() < groups::MAX_GROUPS ? ctl.queued() : ctl.current();
        groups::TrackViews tv {};
        for (int t = 0; t < N; ++t)
            tv[(size_t) t].state = eng.getLoopEngine (t).getState();
        const auto has = groups::contentMask (groupsConfig, tv);
        const auto r = direction > 0 ? groups::nextStep (groupsConfig, from, has) : groups::prevStep (groupsConfig, from, has);
        switch (r.kind)
        {
            case groups::StepKind::Go: switchToGroup (r.target, false); break;
            case groups::StepKind::StopSequence: ctl.requestStop(); break;
            case groups::StepKind::Stay: break;
        }
    }

    //==========================================================================
    // ---- tempo ----------------------------------------------------------------------
    bool tempoLocked()
    {
        if (masterLoopLength > 0) return true;
        for (int t = 0; t < N; ++t)
            if (eng.getLoopEngine (t).getState() != LoopState::Empty)
                return true;
        return false;
    }

    /** mirror of MainComponent::setBpm */
    void setBpm (double bpm)
    {
        if (tempoLocked())
        {
            showNotice ("Tempo is locked while loops exist - clear all first");
            return;
        }
        if (tempoState.mode != tempo::Mode::SetTempo)
            return;
        tempoState.bpm = tempo::clampBpm (bpm);
        applyTempoState();
    }

    /** mirror of MainComponent::setDrumTempo + DrumController::setGroove (tempo part): the drum clock owns the grid. */
    bool selectGroove (const drums::Groove& g, bool adoptBpm = true)
    {
        if (tempoLocked())
        {
            if (tempoState.beatsPerBar != g.beatsPerBar || tempoState.compound != g.compound)
            {
                showNotice ("groove doesn't fit the loops");
                return false;
            }
        }
        else
        {
            tempoState.mode = tempo::Mode::SetTempo;
            if (adoptBpm)
                tempoState.bpm = tempo::clampBpm ((double) g.bpm);
            tempoState.beatsPerBar = g.beatsPerBar;
            tempoState.compound = g.compound;
            applyTempoState();
        }
        eng.getDrums().publishGroove (std::make_unique<drums::Groove> (g));
        drumsHaveGroove = true;
        drumSettings.grooveId = g.id;
        return true;
    }

    /** mirror of DrumController::toggleStartStop (+ start()'s "needs a groove and a grid" refusals, without the notices). */
    void drumsToggleStartStop()
    {
        auto& dc = eng.getDrums().control();
        if (dc.running.load (std::memory_order_relaxed) || dc.armed.load (std::memory_order_relaxed))
        {
            dc.requestStop();
            return;
        }
        if (! drumsHaveGroove || publishedShape.barSamples() <= 0)
            return;
        dc.stopAtLoopStart.store (false);
        dc.requestStart (drums::StartKind::AtBoundary);
    }

    /** mirror of DrumController::playFill: only while a groove is running. */
    void drumsPlayFill()
    {
        if (drumsHaveGroove && eng.getDrums().control().running.load (std::memory_order_relaxed))
            eng.getDrums().control().requestFill();
    }

    void applyTempoState()
    {
        if (drumsHaveGroove)
            tempoState.mode = tempo::Mode::SetTempo;   // the drum clock owns the grid (MainComponent::drumsOwnTempo)
        tempoState.sanitise();
        auto& tc = eng.getTempo();
        const bool wasOn = tc.metronomeOn.load (std::memory_order_relaxed);
        tc.metronomeOn.store (tempoState.metronomeOn, std::memory_order_relaxed);
        tc.clickLevel.store (tempoState.clickLevel, std::memory_order_relaxed);
        publishTempoShape (tempoState.metronomeOn && ! wasOn);
    }

    void publishTempoShape (bool forceRestartClick = false)
    {
        const double sr = eng.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
        const auto shape = tempo::makeShape (tempoState, masterLoopLength, masterBars, sr);
        auto& tc = eng.getTempo();
        if (! (shape == publishedShape))
        {
            publishedShape = shape;
            tc.publishShape (shape);
            forceRestartClick = true;
        }
        if (forceRestartClick)
            tc.idleResetSerial.fetch_add (1, std::memory_order_relaxed);
    }

    void onMasterChanged()
    {
        const double sr = eng.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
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
    }

    //==========================================================================
    // ---- session load (applyLoadedSession) -----------------------------------------------
    void applyLoadedSession (const session::SessionModel& m, const std::array<bool, N>& /*installed*/)
    {
        clearUndo.discard();
        for (int t = 0; t < N; ++t)
        {
            const auto& tm = m.tracks[(size_t) t];
            auto& ts = eng.getTrackState (t);
            ts.volume.store (tm.volume, std::memory_order_relaxed);
            ts.muted.store (tm.muted, std::memory_order_relaxed);
            ts.soloed.store (tm.soloed, std::memory_order_relaxed);
        }
        masterLoopLength = m.masterLoopLength;
        masterTrackIndex = m.masterLoopLength > 0 ? m.masterTrack : 0;
        eng.setMasterLength (masterLoopLength, masterTrackIndex);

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
            applyTempoState();
            onMasterChanged();
            if (haveTempo && masterLoopLength > 0 && savedBars >= 1 && savedBars <= tempo::MAX_BARS)
            {
                masterBars = savedBars;
                publishTempoShape();
            }
        }

        // APP-M5: a session without drums / groups resets them (the gig has no settings file: user layout = factory default)
        {
            bool own = false;
            const auto ds = songapply::resolveDrums (m.drums, drumSettings, own);
            // mirror of DrumController::applySettings (fromUser = false): a different / removed groove stops the drums
            // (a song or session never carries running drums along) and the fill cadence is pushed to the engine.
            if (ds.grooveId != drumSettings.grooveId || ! own)
                eng.getDrums().control().requestStop();
            drumSettings = ds;
            drumsHaveGroove = own;
            eng.getDrums().control().fillEvery.store (ds.fillEvery);
            bool invalid = false;
            applyGroupsConfig (songapply::resolveGroups (m.groups, groups::GroupsConfig::makeDefault(), invalid));
        }
        eng.getGroups().setCurrent (defaultCurrentGroup());
    }

    //==========================================================================
    // ---- timerCallback (functional part), call ~60 Hz ----------------------------------------
    void onTimer()
    {
        auto& audioState = eng.getAudioState();
        const auto epoch = audioState.prepareEpoch.load (std::memory_order_relaxed);
        const bool restarted = epoch != lastPrepareEpoch;
        lastPrepareEpoch = epoch;
        const bool rateChanged = audioState.sampleRateChanged.exchange (false, std::memory_order_relaxed);
        // AUD-M5: a same-rate restart keeps the loops (parked Stopped); only a rate change / first start clears them
        if (restarted && ! rateChanged && audioState.loopsKeptOnPrepare.load (std::memory_order_relaxed))
        {
            clearUndo.discard();
            eng.getDrums().control().requestCancelArm();   // mirror of drumController->cancelArm()
        }
        else if (rateChanged || restarted)
            clearAllTracks();

        if (clearUndo.isValid())
            clearUndo.refresh (nowMs(), clearUndoContext(), anyTrackBusy());   // mirror of timerCallback

        for (int t = 0; t < N; ++t)
        {
            auto& ts = eng.getTrackState (t);
            if (ts.overdubEndedByAudio.exchange (false, std::memory_order_acq_rel))
                eng.getLoopEngine (t).refreshOverdubSnapshot();
        }
        publishTempoShape();
        eng.refreshToneChainLatency();   // mirror of timerCallback (AUD-M7)
    }

    void showNotice (const char* text) { notices.emplace_back (text); }

    static const char* stateName (LoopState s)
    {
        switch (s)
        {
            case LoopState::Empty: return "Empty"; case LoopState::Recording: return "Recording";
            case LoopState::Playing: return "Playing"; case LoopState::Overdubbing: return "Overdubbing";
            case LoopState::Stopped: return "Stopped"; case LoopState::Armed: return "Armed";
        }
        return "?";
    }

private:
    struct PedalCycle { int button = -1; double timeMs = 0.0; };

    AudioEngine& eng;
    unsigned lastPrepareEpoch = 0;
    std::array<std::unique_ptr<PedalGestureRecognizer>, PedalLayout::MAX_BUTTONS> recognizers;
    std::array<bool, PedalLayout::MAX_BUTTONS> physicallyDown {};
    std::array<PedalCycle, N> lastPedalCycle {};
    std::array<LoopState, N> stateBeforeLastPedalTap {};
};
} // namespace gig
