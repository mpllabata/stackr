// Design A ("deck") UI wiring for MainComponent. Kept in its own translation unit so the UI rebuild does not
// touch the audio / session / pedal logic in MainComponent.cpp. See docs/superpowers/specs/2026-10-24-ui-deck-design.md.
#include "MainComponent.h"
#include "UI/Dialogs.h"

#include <cmath>
#include <cstdlib>

using namespace miggy::deck;
namespace th = miggy::theme;

namespace
{
    //==========================================================================
    // STACKR_DEMO=1|2 (default OFF): installs synthetic loops into the REAL engine (same path as opening a
    // session) so screenshots show real waveforms and moving playheads without hardware. Only audio is
    // synthetic; every string and state on screen still comes from the real app state.
#if JUCE_DEBUG   // APP-L10: demo/perf env hooks are Debug-only
    std::vector<float> synthLoop (int track, std::int64_t len, double sr)
    {
        std::vector<float> out ((size_t) len, 0.0f);
        const double beat = 60.0 / 96.0;
        const double freqs[3][4] = { { 82.4, 82.4, 110.0, 98.0 }, { 164.8, 196.0, 220.0, 196.0 }, { 246.9, 329.6, 293.7, 329.6 } };
        const int notesPerBeat = track == 0 ? 2 : (track == 1 ? 1 : 1);
        for (std::int64_t i = 0; i < len; ++i)
        {
            const double t = (double) i / sr;
            const double noteLen = beat / notesPerBeat;
            const int noteIdx = (int) (t / noteLen);
            const double local = t - noteIdx * noteLen;
            const double f = freqs[track][(noteIdx / notesPerBeat) % 4] * (track == 0 && (noteIdx & 1) ? 0.5 : 1.0);
            const double env = std::exp (-local * (track == 0 ? 9.0 : 3.5)) * (0.45 + 0.55 * std::abs (std::sin (noteIdx * 1.7 + track)));
            out[(size_t) i] = (float) (0.8 * env * (std::sin (6.2831853 * f * t) + 0.4 * std::sin (6.2831853 * 2 * f * t)) / 1.4);
        }
        return out;
    }
#endif
}

//==============================================================================
void MainComponent::setupDeck()
{
    PlayView::Slots slots;
    slots.tempoStrip = &tempoStrip;
    slots.toneStrip = toneStrip.get();
    slots.inputMeter = &inputMeter;
    slots.inputGain = inputGainKnob.get();
    slots.monitorGain = monitorVolumeKnob.get();
    slots.latency = &latencyDisplay;
    slots.glitch = &glitchIndicator;
    slots.fileButton = &fileButton;
    slots.drum = &drumIndicator;
    playContainer.setSlots (slots);

    loadTrackNames();

    for (int t = 0; t < NUM_TRACKS; ++t)
    {
        auto& lane = *trackRows[t];
        if (trackNames[(size_t) t].isNotEmpty())
            lane.setName (trackNames[(size_t) t]);

        lane.onPress = [this, t]
        {
            if (activeTrack != t)
                setActiveTrack (t);
            grabKeyboardFocus();
            handleMainButtonTap (t);
        };
        lane.onSelect = [this, t] { if (activeTrack != t) setActiveTrack (t); grabKeyboardFocus(); };   // shortcuts keep working after a click
        lane.onMultiplierClicked = [this, t]
        {
            const int m = trackMultiplier[t] == 1 ? 2 : (trackMultiplier[t] == 2 ? 4 : 1);
            trackMultiplier[t] = m;
            trackRows[t]->setMultiplier (m);
        };
        lane.onRename = [this, t] { renameTrack (t); };
        lane.onContextMenu = [this, t] (juce::Point<int> p) { showTrackMenu (t, p); };
    }

    auto& blocks = playContainer.groups;
    blocks.onLetterClicked = [this] (int group) { switchToGroup (group, false); };
    blocks.onModeClicked = [this] (int group) { showGroupMenu (group, juce::Desktop::getMousePosition()); };
    blocks.onBlockMenu = [this] (int group, juce::Point<int> p) { showGroupMenu (group, p); };
    blocks.onLaneDropped = [this] (TrackLane& lane, int, int toGroup)
    {
        moveTrackToGroup (lane.getTrackIndex(), toGroup == GroupsView::newGroupTag ? groups::MAX_GROUPS : toGroup);
    };
    blocks.canCreateGroup = [this] (TrackLane& lane)
    {
        return groupsConfig.firstUnusedGroup() >= 0 && groupsConfig.trackCount (groupsConfig.groupForTrack (lane.getTrackIndex())) > 1;
    };

    playContainer.header.onTempoClicked = [this] { playContainer.setTempoDrawerOpen (! playContainer.isTempoDrawerOpen()); };
    playContainer.footer.onPrevTone = [this] { toneStrip->prevTone(); };
    playContainer.footer.onNextTone = [this] { toneStrip->nextTone(); };
    playContainer.footer.onToggleClick = [this]
    {
        tempoState.metronomeOn = ! tempoState.metronomeOn;
        applyTempoState (true);
    };
    playContainer.footer.onToneNameClicked = [this] { playContainer.setToneDrawerOpen (! playContainer.isToneDrawerOpen()); };
    playContainer.onFrame = [this] (double) { sampleDeckTransport(); };

#if JUCE_DEBUG   // APP-L10: STACKR_DEMO installs synthetic loops into the real engine; never in a shipped build
    if (const char* d = std::getenv ("STACKR_DEMO"))
    {
        const int mode = juce::jmax (1, juce::String (d).getIntValue());
        deckDemo = true;

        // The engine's loop buffers exist only once the audio device has started: retry for a few seconds.
        auto attempt = std::make_shared<std::function<void (int)>>();
        *attempt = [safe = juce::Component::SafePointer<MainComponent> (this), mode, attempt] (int triesLeft)
        {
            if (safe == nullptr)
                return;
            auto& self = *safe;
            const double sr = self.audioEngine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
            const std::int64_t len = (std::int64_t) (sr * 60.0 / 96.0 * 16.0);       // 4 bars at 96 BPM
            if (len >= self.audioEngine.getLoopEngine (0).getBufferCapacity())
            {
                if (triesLeft > 0)
                    juce::Timer::callAfterDelay (400, [attempt, triesLeft] { (*attempt) (triesLeft - 1); });
                return;
            }

            session::SessionModel m;
            m.masterLoopLength = len;
            m.masterTrack = 0;
            std::array<bool, NUM_TRACKS> installed {};
            for (int t = 0; t < 3; ++t)
            {
                const auto loop = synthLoop (t, len, sr);
                installed[(size_t) t] = self.audioEngine.getLoopEngine (t).installLoop (loop.data(), len, nullptr, 0);
                m.tracks[(size_t) t].length = len;
                m.tracks[(size_t) t].volume = 0.06f;                                  // keep the demo quiet
                self.audioEngine.getTrackState (t).volume.store (0.06f, std::memory_order_relaxed);
            }
            self.tempoState.mode = tempo::Mode::SetTempo;
            self.tempoState.bpm = 96.0;
            self.applyLoadedSession (m, installed);

            // three real groups: [track 1] Free (plays through), [track 2] Exclusive, [tracks 3+4] Exclusive
            auto c = self.groupsConfig;
            c.groupOf = { 0, 1, 2, 2 };
            c.g[0].mode = groups::Mode::Free;
            c.g[1].mode = groups::Mode::Exclusive;
            c.g[2].mode = groups::Mode::Exclusive;
            self.applyGroupsConfig (c, false);
            self.audioEngine.getGroups().setCurrent (1);

            self.pedalResumeAll();                                 // real resume: tracks 1 and 2 start playing
            if (mode >= 2)
                self.audioEngine.getGroups().requestSwitch (2);    // real queued change -> NEXT badge, then LIVE
            self.setActiveTrack (1);
        };
        juce::MessageManager::callAsync ([attempt] { (*attempt) (25); });
    }
#endif

    refreshDeckBlocks();
    updateDeckChrome();
}

//==============================================================================
void MainComponent::refreshDeckBlocks()
{
    auto& ctl = audioEngine.getGroups();
    const int cur = ctl.current(), queued = ctl.queued(), reps = ctl.repeatsDone();
    const auto& cfg = groupsConfig;

    static groups::GroupsConfig lastCfg;
    static int lastCur = -9, lastQueued = -9, lastReps = -9;
    if (deckSignature != 0 && cfg == lastCfg && cur == lastCur && queued == lastQueued && reps == lastReps)
        return;
    deckSignature = 1;
    lastCfg = cfg; lastCur = cur; lastQueued = queued; lastReps = reps;

    std::vector<GroupsView::BlockSpec> specs;
    for (int g = 0; g < groups::MAX_GROUPS; ++g)
    {
        if (cfg.trackCount (g) == 0)
            continue;
        GroupsView::BlockSpec b;
        b.tag = g;
        const bool inSet = cfg.inSet (g);
        b.info.letter = juce::String::charToString ((juce::juce_wchar) groups::GroupsConfig::letter (g));
        b.info.name = juce::String (cfg.displayName (g));
        b.info.mode = cfg.g[(size_t) g].mode == groups::Mode::Free ? "FREE" : (cfg.isStep (g) ? "STEP" : "EXCLUSIVE");
        b.info.plainLetter = ! inSet;
        b.info.alwaysLive = ! inSet;
        b.info.switchable = inSet;
        b.info.badge = inSet ? juce::String() : juce::String ("PLAYS THROUGH");
        b.info.status = ! inSet ? GroupInfo::Status::Live
                        : (g == queued ? GroupInfo::Status::Next : (g == cur ? GroupInfo::Status::Live : GroupInfo::Status::Idle));
        if (cfg.isStep (g))
        {
            b.info.chips.push_back ("STEP " + juce::String (cfg.stepIndex (g) + 1) + "/" + juce::String (cfg.numSteps()));
            if (g == cur)
            {
                const int rep = cfg.repeatCount (g);
                const bool counting = cfg.advance == groups::Advance::Auto && rep > 0;
                const int k = counting ? std::min (reps + 1, rep) : reps + 1;
                b.info.chips.push_back ("REPEAT " + juce::String (k) + (counting ? "/" + juce::String (rep) : juce::String()));
            }
        }
        for (int t = 0; t < NUM_TRACKS; ++t)
            if (cfg.groupForTrack (t) == g)
                b.lanes.push_back (trackRows[t].get());
        specs.push_back (std::move (b));
    }
    playContainer.groups.setBlocks (specs);
}

//==============================================================================
void MainComponent::updateDeckChrome()
{
    DeckHeader::View hv;
    DeckFooter::View fv;

    const double sr = audioEngine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
    hv.beatsPerBar = tempoState.beatsPerBar;
    hv.compound = tempoState.compound;
    hv.setTempo = tempoState.mode == tempo::Mode::SetTempo;
    hv.bpm = hv.setTempo ? tempoState.bpm : publishedShape.bpm (sr);

    const auto dot = juce::String (juce::CharPointer_UTF8 (" \xC2\xB7 "));
    if (songController != nullptr)
    {
        const auto* song = songController->getActiveSong();
        const auto pos = songController->positionText();
        hv.subtitle = song != nullptr ? "Song " + (pos.isNotEmpty() ? pos + dot : juce::String()) + song->name
                                      : juce::String ("No song");
    }

    const auto& list = toneStrip->getToneList();
    const int idx = list.getIndex(), count = list.size();
    fv.toneLabel = (idx >= 0 ? "TONE " + juce::String (idx + 1) + "/" + juce::String (count) : juce::String ("TONE"))
                   + dot + "GUITAR RIG 7";
    fv.toneName = "No tone";
    if (idx >= 0)
        for (auto& tone : toneStrip->getTones())
            if (tone.id == list.getCurrentId())
                fv.toneName = tone.name;
    fv.hintLine1 = pedalHintText();
    if (fv.hintLine1.trim() == "Pedal")
        fv.hintLine1 = {};                                  // nothing mapped: hide the pedal line
    fv.hintLine2 = "Tap a track: record / play / overdub" + dot + "tap a block letter to switch";
    fv.clickOn = tempoState.metronomeOn;

    if (groupsPage != nullptr)
    {
        std::array<juce::String, NUM_TRACKS> names;
        for (int t = 0; t < NUM_TRACKS; ++t)
            names[(size_t) t] = trackRows[t]->getName();
        groupsPage->setTrackNames (names);
        const auto* song = songController != nullptr ? songController->getActiveSong() : nullptr;
        groupsPage->setSongName (song != nullptr ? song->name : juce::String());
    }
    playContainer.header.setView (hv);
    playContainer.footer.setView (fv);
}

juce::String MainComponent::pedalHintText() const
{
    juce::String text = "Pedal ";
    const auto layout = midiPedalController != nullptr ? midiPedalController->getLayout() : nullptr;
    if (layout == nullptr)
        return text;
    const auto dot = juce::String (juce::CharPointer_UTF8 (" \xC2\xB7 "));
    int shown = 0;
    for (int i = 0; i < layout->numButtons() && shown < 4; ++i)
    {
        const auto& a = layout->button (i).tap;
        juce::String label;
        switch (a.id)
        {
            case PedalActionId::TrackCycle:   label = trackNames[(size_t) juce::jlimit (0, NUM_TRACKS - 1, a.track)]; break;
            
            case PedalActionId::NextTone:     label = "Tone +"; break;
            case PedalActionId::PrevTone:     label = "Tone -"; break;
            case PedalActionId::StopAll:      label = "Stop all"; break;
            case PedalActionId::ResumeAll:    label = "Resume"; break;
            case PedalActionId::SwitchGroup:  label = "Group " + juce::String::charToString ((juce::juce_wchar) groups::GroupsConfig::letter (a.track)); break;
            case PedalActionId::NextStep:     label = "Next step"; break;
            case PedalActionId::PrevStep:     label = "Prev step"; break;
            case PedalActionId::Undo:         label = "Undo"; break;
            default: break;
        }
        if (label.isEmpty())
            continue;
        text += (shown == 0 ? " " : dot) + juce::String (i + 1) + " " + label;
        ++shown;
    }
    return text;
}

//==============================================================================
void MainComponent::sampleDeckTransport()
{
    auto& header = playContainer.header;
    const auto pos = audioEngine.getTempo().displayPos.load (std::memory_order_relaxed);
    if (publishedShape.valid() && pos != TempoControl::kNoPos)
    {
        const auto p = (masterLoopLength > 0 && pos >= 0) ? pos % masterLoopLength : pos;
        const auto bb = tempo::barBeatAt (publishedShape, p);
        header.setPosition (true, pos < 0, (long long) bb.bar + 1, bb.beat);
    }
    else
        header.setPosition (false, false, 1, 0);
}

void MainComponent::layoutPlayOverlays()
{
    // "No device" and the transient notice float over the bottom of the track area.
    auto area = (currentPage == Page::Play ? playContainer.groups.getBounds().translated (playContainer.getX(), playContainer.getY())
                                           : playContainer.getBounds()).reduced (32, 12);
    sampleRateNoticeLabel.setBounds (area.removeFromBottom (30).withSizeKeepingCentre (juce::jmin (area.getWidth(), 520), 30));
    area.removeFromBottom (6);
    {
        auto row = area.removeFromBottom (30).withSizeKeepingCentre (juce::jmin (area.getWidth(), 760), 30);
        exclusiveHintButton.setBounds (row.removeFromRight (130));
        exclusiveHintLabel.setBounds (row);
        area.removeFromBottom (6);
    }
    noDeviceLabel.setBounds (area.removeFromBottom (32));
}

//==============================================================================
//==============================================================================
void MainComponent::showTrackMenu (int t, juce::Point<int> screenPos)
{
    auto& le = audioEngine.getLoopEngine (t);
    auto& ts = audioEngine.getTrackState (t);
    const auto st = le.getState();
    const auto& cfg = groupsConfig;
    const int own = cfg.groupForTrack (t);

    const char* pressLabel = "Record";
    switch (st)
    {
        case LoopState::Empty:       pressLabel = "Record"; break;
        case LoopState::Armed:       pressLabel = "Cancel queued recording"; break;
        case LoopState::Recording:   pressLabel = "Close loop and play"; break;
        case LoopState::Playing:     pressLabel = "Overdub"; break;
        case LoopState::Overdubbing: pressLabel = "Stop overdub"; break;
        case LoopState::Stopped:     pressLabel = "Play"; break;
    }
    const bool canStop = st == LoopState::Playing || st == LoopState::Overdubbing || st == LoopState::Armed;
    const bool muted = ts.muted.load (std::memory_order_relaxed), soloed = ts.soloed.load (std::memory_order_relaxed);
    const float vol = ts.volume.load (std::memory_order_relaxed);

    juce::PopupMenu volume;
    const int pct[] = { 150, 125, 100, 75, 50, 25 };
    for (int p : pct)
        volume.addItem (300 + p, juce::String (p) + "%", true, std::abs (vol * 100.0f - (float) p) < 3.0f);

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
    m.addItem (1, pressLabel);
    m.addItem (2, "Stop", canStop);
    m.addSeparator();
    m.addItem (3, "Undo overdub", ts.undoAvailable.load (std::memory_order_relaxed));
    m.addItem (4, "Redo overdub", ts.redoAvailable.load (std::memory_order_relaxed));
    m.addItem (5, "Clear track", st != LoopState::Empty);
    m.addSeparator();
    m.addItem (6, "Mute", true, muted);
    m.addItem (7, "Solo", true, soloed);
    m.addSubMenu ("Volume", volume);
    m.addSeparator();
    m.addSubMenu ("Move to group", move);
    m.addItem (8, "Track settings...");
    m.addItem (10, "Rename...");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> (screenPos.x, screenPos.y, 1, 1)),
                     [safe = juce::Component::SafePointer<MainComponent> (this), t] (int r)
                     {
                         if (safe == nullptr || r == 0)
                             return;
                         auto& self = *safe;
                         auto& ts2 = self.audioEngine.getTrackState (t);
                         switch (r)
                         {
                             case 1:  self.setActiveTrack (t); self.handleMainButtonTap (t); break;
                             case 2:
                             {
                                 // APP-L3: the menu was built from the state at OPEN time; act on the state NOW
                                 // (an Armed track may have started recording meanwhile: Stop must not touch it).
                                 auto& le2 = self.audioEngine.getLoopEngine (t);
                                 const auto now = le2.getState();
                                 if (now == LoopState::Playing || now == LoopState::Overdubbing || now == LoopState::Armed)
                                     le2.stop();
                                 break;
                             }
                             case 3:  self.setActiveTrack (t); self.undoActiveTrack(); break;
                             case 4:  self.setActiveTrack (t); self.redoActiveTrack(); break;
                             case 5:  self.clearTrack (t); break;
                             case 6:  if (self.trackRows[t]->onMuteToggled) self.trackRows[t]->onMuteToggled(); break;
                             case 7:  if (self.trackRows[t]->onSoloToggled) self.trackRows[t]->onSoloToggled(); break;
                             case 8:  self.openGroupsPage (self.groupsConfig.groupForTrack (t)); break;
                             case 10: self.renameTrack (t); break;
                             case 110: self.moveTrackToGroup (t, groups::MAX_GROUPS); break;
                             default:
                                 if (r >= 100 && r < 100 + groups::MAX_GROUPS)
                                     self.moveTrackToGroup (t, r - 100);
                                 else if (r >= 300 + 25 && r <= 300 + 150)
                                 {
                                     const float v = (float) (r - 300) / 100.0f;
                                     ts2.volume.store (v, std::memory_order_relaxed);
                                     self.trackRows[t]->setVolume (v);
                                 }
                                 break;
                         }
                     });
}

void MainComponent::showGroupMenu (int group, juce::Point<int> screenPos)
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
    m.addItem (231, "Switch to this group now", inSet && group != ctl.current() && groupHasContentNow (group));
    m.addSeparator();
    m.addSubMenu ("Mode", mode);
    m.addSubMenu ("Switch timing", timing, inSet);
    m.addSubMenu ("Outgoing", outgoing, inSet);
    m.addSeparator();
    m.addItem (230, "Rename...");
    m.addItem (232, "Group settings...");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> (screenPos.x, screenPos.y, 1, 1)),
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

//==============================================================================
void MainComponent::renameTrack (int t)
{
    miggy::dialogs::promptText ("Rename track", "Name for track " + juce::String (t + 1) + ":", trackRows[t]->getName(),
                                [safe = juce::Component::SafePointer<MainComponent> (this), t] (const juce::String& text)
                                {
                                    if (safe == nullptr)
                                        return;
                                    safe->trackNames[(size_t) t] = text.substring (0, 28);
                                    safe->trackRows[t]->setName (safe->trackNames[(size_t) t]);
                                    safe->saveTrackNames();
                                });
}

void MainComponent::loadTrackNames()
{
    if (auto* settings = audioEngine.getUserSettings())
    {
        const auto parsed = juce::JSON::parse (settings->getValue ("trackNames"));
        if (auto* arr = parsed.getArray())
            for (int i = 0; i < juce::jmin (NUM_TRACKS, arr->size()); ++i)
                trackNames[(size_t) i] = (*arr)[i].toString();
    }
    for (int i = 0; i < NUM_TRACKS; ++i)
        if (trackNames[(size_t) i].isEmpty())
            trackNames[(size_t) i] = trackRows[i]->getName();
}

void MainComponent::saveTrackNames()
{
    if (auto* settings = audioEngine.getUserSettings())
    {
        juce::Array<juce::var> arr;
        for (auto& n : trackNames)
            arr.add (n);
        settings->setValue ("trackNames", juce::JSON::toString (juce::var (arr), true));
        settings->saveIfNeeded();
    }
}
