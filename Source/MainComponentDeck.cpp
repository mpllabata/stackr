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

    auto& groups = playContainer.groups;
    groups.onLetterClicked = [this] (int block) { switchToSection (block); };
    groups.onModeClicked = [this] (int block) { toggleSectionMode (block); };
    groups.onBlockMenu = [this] (int block, juce::Point<int> p) { showBlockMenu (block, p); };
    groups.onLaneDropped = [this] (TrackLane& lane, int from, int to) { moveLaneToBlock (lane.getTrackIndex(), from, to); };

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

    if (const char* d = std::getenv ("STACKR_DEMO"))
    {
        const int mode = juce::jmax (1, juce::String (d).getIntValue());
        deckDemo = true;

        const double sr = audioEngine.getAudioState().currentSampleRate.load (std::memory_order_relaxed);
        const std::int64_t len = (std::int64_t) (sr * 60.0 / 96.0 * 16.0);       // 4 bars at 96 BPM
        if (len < audioEngine.getLoopEngine (0).getBufferCapacity())
        {
            session::SessionModel m;
            m.masterLoopLength = len;
            m.masterTrack = 0;
            std::array<bool, NUM_TRACKS> installed {};
            for (int t = 0; t < 3; ++t)
            {
                const auto loop = synthLoop (t, len, sr);
                installed[(size_t) t] = audioEngine.getLoopEngine (t).installLoop (loop.data(), len, nullptr, 0);
                m.tracks[(size_t) t].length = len;
                m.tracks[(size_t) t].volume = 0.06f;                              // keep the demo quiet
                audioEngine.getTrackState (t).volume.store (0.06f, std::memory_order_relaxed);
            }
            tempoState.mode = tempo::Mode::SetTempo;
            tempoState.bpm = 96.0;
            applyLoadedSession (m, installed);

            // two real sections: [track 1] plays through (free), [2] and [3, 4] switch
            sections::SectionLayout l = sections::SectionLayout::makeDefault();
            l.count = 3;
            l.sectionOf = { 0, 1, 2, 2 };
            l.mode[0] = sections::Mode::Free;
            applySectionLayout (l, false);
            audioEngine.getSections().setCurrent (1);

            pedalResumeAll();                                  // real resume: tracks 1 and 2 start playing
            if (mode >= 2)
                audioEngine.getSections().requestSwitch (2);   // real queued switch -> NEXT badge, then LIVE
        }
        setActiveTrack (1);
    }

    refreshDeckBlocks (true);
    updateDeckChrome();
}

//==============================================================================
void MainComponent::refreshDeckBlocks (bool force)
{
    auto& ctl = audioEngine.getSections();
    const int n = sectionLayout.numSections();
    const int cur = ctl.current();
    const int queued = ctl.queued();

    const std::uint64_t sig = (std::uint64_t) sectionLayout.pack() | ((std::uint64_t) (cur + 1) << 32)
                              | ((std::uint64_t) (queued + 1) << 40);
    if (! force && sig == deckSignature)
        return;
    deckSignature = sig;

    std::vector<GroupsView::BlockSpec> specs;
    specs.reserve ((size_t) n);
    int letterIndex = 0;
    for (int s = 0; s < n; ++s)
    {
        GroupsView::BlockSpec b;
        const bool switching = sectionLayout.isSwitching (s);
        b.info.letter = switching ? juce::String::charToString ((juce::juce_wchar) ('A' + letterIndex++)) : juce::String ("F");
        b.info.name = n == 1 ? juce::String ("All tracks") : "Section " + juce::String (s + 1);
        b.info.mode = switching ? "SWITCHING" : "FREE";
        b.info.plainLetter = ! switching;
        b.info.alwaysLive = ! switching;
        b.info.switchable = switching;
        b.info.badge = switching ? juce::String() : juce::String ("PLAYS THROUGH");
        b.info.status = ! switching ? GroupInfo::Status::Live
                        : (s == queued ? GroupInfo::Status::Next : (s == cur ? GroupInfo::Status::Live : GroupInfo::Status::Idle));
        for (int t = 0; t < NUM_TRACKS; ++t)
            if (sectionLayout.sectionForTrack (t) == s)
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
            case PedalActionId::SwitchSection: label = "Section " + juce::String (a.track + 1); break;
            case PedalActionId::NextSection:  label = "Next section"; break;
            case PedalActionId::NextTone:     label = "Tone +"; break;
            case PedalActionId::PrevTone:     label = "Tone -"; break;
            case PedalActionId::StopAll:      label = "Stop all"; break;
            case PedalActionId::ResumeAll:    label = "Resume"; break;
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
    noDeviceLabel.setBounds (area.removeFromBottom (32));
}

//==============================================================================
void MainComponent::toggleSectionMode (int s)
{
    auto l = sectionLayout;
    l.mode[(size_t) s] = l.mode[(size_t) s] == sections::Mode::Switching ? sections::Mode::Free : sections::Mode::Switching;
    applySectionLayout (l, true);
}

void MainComponent::moveLaneToBlock (int t, int from, int to)
{
    auto l = sectionLayout;
    const bool changed = to > from ? l.dragRowDown (t) : l.dragRowUp (t);
    if (changed)
        applySectionLayout (l, true);
    else
        showNotice ("Tracks keep their order - drag the first or last track of a block onto its neighbour");
}

//==============================================================================
void MainComponent::showTrackMenu (int t, juce::Point<int> screenPos)
{
    auto& le = audioEngine.getLoopEngine (t);
    auto& ts = audioEngine.getTrackState (t);
    const auto st = le.getState();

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
    auto canMove = [&] (bool down)
    {
        auto l = sectionLayout;
        return down ? l.dragRowDown (t) : l.dragRowUp (t);
    };

    juce::PopupMenu volume;
    const int pct[] = { 150, 125, 100, 75, 50, 25 };
    for (int p : pct)
        volume.addItem (100 + p, juce::String (p) + "%", true, std::abs (vol * 100.0f - (float) p) < 3.0f);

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
    m.addItem (8, sectionLayout.numSections() == 1 ? "Split into a new section below" : "Move to section below", canMove (true));
    m.addItem (9, "Move to section above", canMove (false));
    m.addSeparator();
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
                             case 2:  self.audioEngine.getLoopEngine (t).stop(); break;
                             case 3:  self.setActiveTrack (t); self.undoActiveTrack(); break;
                             case 4:  self.setActiveTrack (t); self.redoActiveTrack(); break;
                             case 5:  self.clearTrack (t); break;
                             case 6:  if (self.trackRows[t]->onMuteToggled) self.trackRows[t]->onMuteToggled(); break;
                             case 7:  if (self.trackRows[t]->onSoloToggled) self.trackRows[t]->onSoloToggled(); break;
                             case 8:  self.moveLaneToBlock (t, 0, 1); break;
                             case 9:  self.moveLaneToBlock (t, 1, 0); break;
                             case 10: self.renameTrack (t); break;
                             default:
                                 if (r >= 100 + 25 && r <= 100 + 150)
                                 {
                                     const float v = (float) (r - 100) / 100.0f;
                                     ts2.volume.store (v, std::memory_order_relaxed);
                                     self.trackRows[t]->setVolume (v);
                                 }
                                 break;
                         }
                     });
}

void MainComponent::showBlockMenu (int block, juce::Point<int> screenPos)
{
    if (block < 0 || block >= sectionLayout.numSections())
        return;
    const bool switching = sectionLayout.isSwitching (block);
    auto& ctl = audioEngine.getSections();
    const bool isCurrentOrQueued = block == ctl.current() || block == ctl.queued();

    juce::PopupMenu tail;
    for (int i = 0; i < sections::NUM_TAILS; ++i)
        tail.addItem (200 + i, juce::String (sections::TAIL_MS[i]) + " ms", switching,
                      sectionLayout.tailMs (block) == sections::TAIL_MS[i]);

    juce::PopupMenu m;
    m.addItem (1, isCurrentOrQueued ? "Cancel / stay on this section" : "Switch here at the end of the loop", switching);
    m.addSeparator();
    m.addItem (2, "Switching - plays only while it is current", true, switching);
    m.addItem (3, "Free - plays through, never switched", true, ! switching);
    m.addSubMenu ("Fade-out when switching away", tail, switching);
    m.addSeparator();
    m.addItem (4, "Merge into the section above", block > 0);

    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (juce::Rectangle<int> (screenPos.x, screenPos.y, 1, 1)),
                     [safe = juce::Component::SafePointer<MainComponent> (this), block] (int r)
                     {
                         if (safe == nullptr || r == 0 || block >= safe->sectionLayout.numSections())
                             return;
                         auto& self = *safe;
                         switch (r)
                         {
                             case 1: self.switchToSection (block); break;
                             case 2: if (! self.sectionLayout.isSwitching (block)) self.toggleSectionMode (block); break;
                             case 3: if (self.sectionLayout.isSwitching (block)) self.toggleSectionMode (block); break;
                             case 4: self.moveLaneToBlock (self.sectionLayout.firstTrack (block), block, block - 1); break;
                             default:
                                 if (r >= 200 && r < 200 + sections::NUM_TAILS)
                                 {
                                     auto l = self.sectionLayout;
                                     l.tail[(size_t) block] = r - 200;
                                     self.applySectionLayout (l, true);
                                 }
                                 break;
                         }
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
