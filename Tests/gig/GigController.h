// GigController -- the "app side" of a virtual gig: everything MainComponent does on the message thread
// between a pedal/keyboard event and the LoopEngine / AudioEngine calls, minus the widgets.
//
// ============================  KEEP IN SYNC WITH Source/MainComponent.cpp  ============================
// MainComponent mixes this logic with ~40 UI widgets (thumbnails, labels, FlexBox layout), so it could not be
// extracted without a large, risky refactor. This class is a line-for-line mirror of the decision logic of:
//   handleMainButtonTap(int), clearTrack, clearAllTracks, undo/redoActiveTrack, onPedalAction,
//   pedalTrackCycle / pedalTrackStop / pedalStopAll / pedalResumeAll, keyPressed (space), the section
//   helpers (applySectionLayout, switchToSection, switchToNextSection, trackMayPlayNow, outgoingSectionRecording),
//   the tempo helpers (publishTempoShape, onMasterChanged, applyTempoState) and the functional part of
//   timerCallback (prepareEpoch reset, overdubEndedByAudio, publishTempoShape).
// If you change any of those in MainComponent, change the mirror here too (CODEMAP.md section "Virtual gig").
// Everything the mirror CALLS (LoopEngine, AudioEngine, SectionControl, TempoControl, PedalGestureRecognizer,
// PedalLayout, PedalDoubleTapPlan, ToneSwitcher, SongController) is the real code.
// =======================================================================================================
#pragma once

#include "../../Source/Audio/AudioEngine.h"
#include "../../Source/Midi/PedalConfig.h"
#include "../../Source/Midi/PedalDoubleTapPlan.h"
#include "../../Source/Midi/PedalGestureRecognizer.h"
#include "../../Source/Midi/PedalLayout.h"
#include "../../Source/Session/SessionModel.h"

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
        sectionLayout = sections::SectionLayout::makeDefault();
        eng.getSections().publish (sectionLayout);
        eng.getSections().setCurrent (0);
    }

    //==========================================================================
    // Hooks the rig installs
    std::function<double()> nowMs = [] { return 0.0; };            // simulated clock
    std::function<void (int)> touch = [] (int) {};                  // "a message-thread op changed track t"
    std::function<void()> onNextTone, onPrevTone, onFirstTone;      // tone switching lives in the rig (needs the pump)
    std::function<void (int)> onStepSong;                           // +1 / -1
    /** Known-issue hook: the call that follows starts/stops/swaps a loop under the playhead with no fade (see
        docs/testing/virtual-gig.md, "Known issues"). The rig mutes the click detector for the next block(s) and counts what it saw. */
    std::function<void (const char*)> transition = [] (const char*) {};
    std::function<void (const std::string&)> log = [] (const std::string&) {};   // action trail for failure messages

    //==========================================================================
    // State mirrored from MainComponent
    int64_t masterLoopLength = 0;
    int masterTrackIndex = 0;
    int masterBars = 0;
    int activeTrack = 0;
    unsigned loopEpochCounter = 0;
    tempo::TempoState tempoState;
    tempo::GridShape publishedShape;
    sections::SectionLayout sectionLayout;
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

        {
            auto& ctl = eng.getSections();
            const int sec = sectionLayout.sectionForTrack (trackIndex);
            const auto plan = sections::planPress (sectionLayout, trackIndex, state, ctl.current(), ctl.queued(),
                                                   outgoingSectionRecording (sec));
            switch (plan)
            {
                case sections::PressPlan::Proceed: break;
                case sections::PressPlan::QueueThenProceed: ctl.requestSwitch (sec); break;
                case sections::PressPlan::QueueOnly: ctl.requestSwitch (sec); return;
                case sections::PressPlan::CancelQueueThenProceed: ctl.cancelSwitch(); break;
                case sections::PressPlan::CancelQueueOnly: ctl.cancelSwitch(); return;
                case sections::PressPlan::Refuse: showNotice ("Finish recording before switching sections"); return;
            }
        }

        if (state == LoopState::Empty)
        {
            if (masterLoopLength > 0)
            {
                le.armRecordingAtBoundary();
            }
            else if (tempoState.mode == tempo::Mode::SetTempo && tempoState.countInBars > 0)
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
                publishTempoShape();
                le.armRecordingForCountIn();
                eng.getTempo().requestCountIn (trackIndex, tempoState.countInBars);
            }
            else
            {
                le.startRecording();
            }
        }
        else if (state == LoopState::Armed)
        {
            if (! le.cancelArm())
                handleMainButtonTap (trackIndex);
        }
        else if (state == LoopState::Recording)
        {
            transition ("loop close (playback joins mid-waveform)");
            if (masterLoopLength == 0)
            {
                const bool onGrid = tempoState.mode == tempo::Mode::SetTempo && publishedShape.valid();
                if (onGrid)
                    le.stopRecordingToGrid (publishedShape.barSamples(), tempo::MAX_BARS);
                else
                    le.stopRecordingAndPlay();
                masterLoopLength = le.getLoopLengthSamples();
                masterTrackIndex = trackIndex;
                eng.setMasterLength (masterLoopLength, trackIndex);
                onMasterChanged();
                if (onGrid)
                    le.captureSnapshotAfterGridStop();
            }
            else
            {
                le.stopRecordingQuantized (masterLoopLength, 8);
            }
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
            transition ("resume (hard start)");
            le.resume();
        }
    }

    //==========================================================================
    // ---- tracks ---------------------------------------------------------------
    void setActiveTrack (int index) { activeTrack = juce::jlimit (0, N - 1, index); }

    void clearTrack (int trackIndex)
    {
        log ("clear track " + std::to_string (trackIndex + 1));
        touch (trackIndex);
        transition ("clear (hard stop)");
        eng.getLoopEngine (trackIndex).clear();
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

    void clearAllTracks()
    {
        log ("clear all");
        for (int t = 0; t < N; ++t)
        {
            touch (t);
            transition ("clear (hard stop)");
            eng.getLoopEngine (t).clear();
        }
        ++loopEpochCounter;
        masterLoopLength = 0;
        masterTrackIndex = 0;
        eng.setMasterLength (0, 0);
        onMasterChanged();
        eng.getSections().setCurrent (defaultCurrentSection());
    }

    void undoActiveTrack()
    {
        auto& le = eng.getLoopEngine (activeTrack);
        if (! le.getTrackState().undoAvailable.load (std::memory_order_relaxed))
            return;
        touch (activeTrack);
        log ("undo track " + std::to_string (activeTrack + 1));
        transition ("undo");
        le.undoOverdub();
    }

    void redoActiveTrack()
    {
        auto& le = eng.getLoopEngine (activeTrack);
        if (! le.getTrackState().redoAvailable.load (std::memory_order_relaxed))
            return;
        touch (activeTrack);
        log ("redo track " + std::to_string (activeTrack + 1));
        transition ("redo");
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
                transition ("stop (hard cut)");
                le.stop();
            }
            else if (state == LoopState::Stopped && trackMayPlayNow (t))
            {
                transition ("resume (hard start)");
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
            case PedalActionId::SwitchSection: switchToSection (action.track); break;
            case PedalActionId::NextSection: switchToNextSection(); break;
            case PedalActionId::NextSong: if (onStepSong) onStepSong (+1); break;
            case PedalActionId::PrevSong: if (onStepSong) onStepSong (-1); break;
            case PedalActionId::DrumsStartStop: break;
            case PedalActionId::TapTempo: break;   // tap tempo is covered by TempoTests
        }
    }

    void pedalTrackCycle (int trackIndex, int buttonIndex)
    {
        stateBeforeLastPedalTap[(size_t) trackIndex] = eng.getLoopEngine (trackIndex).getState();
        lastPedalCycle[(size_t) trackIndex] = { buttonIndex, nowMs() };
        setActiveTrack (trackIndex);
        handleMainButtonTap (trackIndex);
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

        if (! revertsFirstTap)
        {
            if (live == LoopState::Playing || live == LoopState::Overdubbing)
            {
                transition ("stop (hard cut)");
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
            transition ("revert overdub (hard swap)");
            le.cancelOverdub();
            live = le.getState();
        }

        if (plan.stopAfter && (live == LoopState::Playing || live == LoopState::Overdubbing
                               || live == LoopState::Stopped))
        {
            transition ("stop (hard cut)");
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
                transition ("stop (hard cut)");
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
                transition ("resume (hard start)");
                le.resume();
            }
        }
    }

    //==========================================================================
    // ---- sections -----------------------------------------------------------------
    int defaultCurrentSection() const
    {
        for (int s = 0; s < sectionLayout.numSections(); ++s)
            if (sectionLayout.isSwitching (s))
                return s;
        return 0;
    }

    void applySectionLayout (const sections::SectionLayout& l)
    {
        const auto old = sectionLayout;
        auto& ctl = eng.getSections();
        const int oldCur = ctl.current();
        ctl.cancelSwitch();
        sectionLayout = l;
        ctl.publish (l);

        int cur = l.sectionForTrack (old.firstTrack (oldCur));
        if (! l.isSwitching (cur))
        {
            cur = -1;
            for (int t = 0; t < N && cur < 0; ++t)
            {
                const auto st = eng.getLoopEngine (t).getState();
                if ((st == LoopState::Playing || st == LoopState::Overdubbing || st == LoopState::Recording)
                    && l.isSwitching (l.sectionForTrack (t)))
                    cur = l.sectionForTrack (t);
            }
            if (cur < 0)
                cur = defaultCurrentSection();
        }
        ctl.setCurrent (cur);
    }

    bool trackMayPlayNow (int trackIndex)
    {
        const int s = sectionLayout.sectionForTrack (trackIndex);
        return ! sectionLayout.isSwitching (s) || s == eng.getSections().current();
    }

    bool outgoingSectionRecording (int targetSection)
    {
        for (int t = 0; t < N; ++t)
        {
            const int s = sectionLayout.sectionForTrack (t);
            if (s != targetSection && sectionLayout.isSwitching (s)
                && eng.getLoopEngine (t).getState() == LoopState::Recording)
                return true;
        }
        return false;
    }

    void switchToSection (int section)
    {
        if (! sectionLayout.isSwitching (section))
            return;
        auto& ctl = eng.getSections();
        if (section == ctl.current() || section == ctl.queued())
        {
            ctl.cancelSwitch();
            return;
        }
        if (outgoingSectionRecording (section))
        {
            showNotice ("Finish recording before switching sections");
            return;
        }
        log ("queue switch to section " + std::to_string (section + 1));
        ctl.requestSwitch (section);
        setActiveTrack (sectionLayout.firstTrack (section));
    }

    void switchToNextSection()
    {
        auto& ctl = eng.getSections();
        const int from = ctl.queued() >= 0 ? ctl.queued() : ctl.current();
        const int next = sections::nextSwitchingSection (sectionLayout, from);
        if (next >= 0)
            switchToSection (next);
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

    void applyTempoState()
    {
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

        if (m.sections.isObject())
        {
            sections::SectionLayout layout;
            if (sections::SectionLayout::fromJson (juce::JSON::toString (m.sections).toStdString(), layout))
                applySectionLayout (layout);
        }
        eng.getSections().setCurrent (defaultCurrentSection());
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
        if (rateChanged || restarted)
            clearAllTracks();

        for (int t = 0; t < N; ++t)
        {
            auto& ts = eng.getTrackState (t);
            if (ts.overdubEndedByAudio.exchange (false, std::memory_order_acq_rel))
                eng.getLoopEngine (t).refreshOverdubSnapshot();
        }
        publishTempoShape();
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
