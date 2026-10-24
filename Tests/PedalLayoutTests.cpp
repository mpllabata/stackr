#include "../Source/Midi/PedalLayout.h"
#include "../Source/Midi/PedalLearner.h"
#include "../Source/Midi/PedalMidiParser.h"
#include "../Source/Midi/PedalGestureRecognizer.h"

#include <cassert>
#include <vector>

static PedalRawMessage cc (int number, int value, int64_t t, int ch = 1)
{ return { PedalMsgType::ControlChange, number, ch, value, t }; }
static PedalRawMessage note (int number, int value, int64_t t, int ch = 1)
{ return { PedalMsgType::Note, number, ch, value, t }; }
static PedalRawMessage pc (int number, int64_t t, int ch = 1)
{ return { PedalMsgType::ProgramChange, number, ch, 127, t }; }

int main()
{
    // --- JSON round trip, default layout ---
    {
        const auto l = PedalLayout::makeDefault();
        auto back = PedalLayout::fromJson (l.toJson());
        assert (back.has_value() && *back == l);
    }

    // --- JSON round trip, edited layout with every kind ---
    {
        auto l = PedalLayout::makeDefault();
        l.setNumButtons (6);
        assert (! l.button (5).bound);
        l.setLearned (4, { PedalMsgType::Note, 60, 3 }, PedalBehaviour::Momentary);
        l.setLearned (5, { PedalMsgType::ProgramChange, 9, 16 }, PedalBehaviour::LatchingToggle);   // PC forced single
        assert (l.button (5).behaviour == PedalBehaviour::SinglePerPress);
        l.button (0).tap = { PedalActionId::NextTone, 0 };
        l.button (1).doubleTap = { PedalActionId::StopAll, 0 };
        auto back = PedalLayout::fromJson (l.toJson());
        assert (back.has_value() && *back == l);
        assert (back->button (4).binding.type == PedalMsgType::Note && back->button (4).binding.channel == 3);
        assert (back->button (0).tap.id == PedalActionId::NextTone);
    }

    // --- Malformed / unknown JSON ---
    {
        assert (! PedalLayout::fromJson ("").has_value());
        assert (! PedalLayout::fromJson ("not json").has_value());
        assert (! PedalLayout::fromJson ("{\"buttons\": []}").has_value());
        // unknown action name -> None, not a failure
        auto l = PedalLayout::makeDefault();
        auto json = l.toJson();
        const std::string needle = "track_cycle";
        json.replace (json.find (needle), needle.size(), "future_action");
        auto parsed = PedalLayout::fromJson (json);
        assert (parsed.has_value() && parsed->button (0).tap.id == PedalActionId::None);
    }

    // --- Action id string round trip + catalog ---
    {
        for (auto a : actionCatalog (4))
            assert (actionIdFromString (actionIdToString (a.id)) == a.id);
        const auto cat = actionCatalog (4);
        assert (cat.front().id == PedalActionId::None);
        assert (! pedalActionIsPlaceholder (PedalActionId::DrumsStartStop) && ! pedalActionIsPlaceholder (PedalActionId::TapTempo));
        assert (! pedalActionIsPlaceholder (PedalActionId::DrumsFill));
        assert (actionIdFromString ("drums_fill") == PedalActionId::DrumsFill);
        assert (actionLabel ({ PedalActionId::DrumsFill, 0 }).find ("fill") != std::string::npos);
        assert (! pedalActionIsPlaceholder (PedalActionId::NextSong) && ! pedalActionIsPlaceholder (PedalActionId::PrevSong));
        assert (actionLabel ({ PedalActionId::DrumsStartStop, 0 }).find ("coming soon") == std::string::npos);
    }

    // --- Group actions (M12): not placeholders; the group index persists; old section names still load ---
    {
        assert (! pedalActionIsPlaceholder (PedalActionId::SwitchGroup));
        assert (! pedalActionIsPlaceholder (PedalActionId::NextStep));
        assert (! pedalActionIsPlaceholder (PedalActionId::PrevStep));
        assert (actionLabel ({ PedalActionId::SwitchGroup, 1 }) == "Switch to group B");
        auto l = PedalLayout::makeDefault();
        l.button (0).setAction (PedalGesture::Tap, { PedalActionId::SwitchGroup, 2 });
        l.button (1).setAction (PedalGesture::Tap, { PedalActionId::NextStep, 0 });
        l.button (2).setAction (PedalGesture::Tap, { PedalActionId::PrevStep, 0 });
        auto back = PedalLayout::fromJson (l.toJson());
        assert (back.has_value());
        assert (back->button (0).tap == (PedalActionRef { PedalActionId::SwitchGroup, 2 }));
        assert (back->button (1).tap.id == PedalActionId::NextStep && back->button (2).tap.id == PedalActionId::PrevStep);
        int switchEntries = 0;
        for (auto a : actionCatalog (4)) if (a.id == PedalActionId::SwitchGroup) ++switchEntries;
        assert (switchEntries == 4);
        // layouts saved by the section version map onto the group actions
        assert (actionIdFromString ("switch_section") == PedalActionId::SwitchGroup);
        assert (actionIdFromString ("next_section") == PedalActionId::NextStep);
        auto json = l.toJson();
        const std::pair<std::string, std::string> renames[] = { { "switch_group", "switch_section" }, { "next_step", "next_section" } };
        for (const auto& pr : renames)
        {
            const std::string& from = pr.first;
            const std::string& to = pr.second;
            for (size_t at = json.find (from); at != std::string::npos; at = json.find (from, at + to.size()))
                json.replace (at, from.size(), to);
        }
        auto old = PedalLayout::fromJson (json);
        assert (old.has_value() && old->button (0).tap == (PedalActionRef { PedalActionId::SwitchGroup, 2 }));
        assert (old->button (1).tap.id == PedalActionId::NextStep);
    }

    // --- setNumButtons clamps; shrinking drops buttons ---
    {
        auto l = PedalLayout::makeDefault();
        l.setNumButtons (99);  assert (l.numButtons() == PedalLayout::MAX_BUTTONS);
        l.setNumButtons (0);   assert (l.numButtons() == PedalLayout::MIN_BUTTONS);
        l.setNumButtons (4);   assert (l.numButtons() == 4 && ! l.button (3).bound);
    }

    // --- Hold only for momentary; learning non-momentary clears Hold ---
    {
        auto l = PedalLayout::makeDefault();
        assert (l.button (0).actionFor (PedalGesture::Hold).id == PedalActionId::TrackClear);
        l.setLearned (0, { PedalMsgType::ControlChange, 10, 1 }, PedalBehaviour::SinglePerPress);
        assert (l.button (0).hold.id == PedalActionId::None);
        assert (l.button (0).actionFor (PedalGesture::Hold).id == PedalActionId::None);
        assert (l.button (0).actionFor (PedalGesture::DoubleTap).id == PedalActionId::TrackStop);   // still offered
        assert (l.findConflict ({ PedalMsgType::ControlChange, 10, 1 }, 0) == -1);
        assert (l.findConflict ({ PedalMsgType::ControlChange, 10, 1 }, 1) == 0);
    }

    // --- match(): momentary / single / latching / note / PC ---
    {
        auto l = PedalLayout::makeDefault();
        l.setNumButtons (8);
        l.setLearned (4, { PedalMsgType::ControlChange, 80, 2 }, PedalBehaviour::SinglePerPress);
        l.setLearned (5, { PedalMsgType::ControlChange, 81, 2 }, PedalBehaviour::LatchingToggle);
        l.setLearned (6, { PedalMsgType::Note, 40, 1 }, PedalBehaviour::Momentary);
        l.setLearned (7, { PedalMsgType::ProgramChange, 5, 1 }, PedalBehaviour::SinglePerPress);

        auto m = l.match (cc (32, 127, 0));
        assert (m && m->buttonIndex == 0 && m->isDown && ! m->oneShot);
        m = l.match (cc (32, 0, 0));
        assert (m && ! m->isDown);

        m = l.match (cc (80, 127, 0, 2));
        assert (m && m->buttonIndex == 4 && m->isDown && m->oneShot);
        assert (! l.match (cc (80, 127, 0, 1)).has_value());   // wrong channel

        // latching: both 127 and 0 are presses
        m = l.match (cc (81, 127, 0, 2)); assert (m && m->isDown && m->oneShot);
        m = l.match (cc (81, 0, 0, 2));   assert (m && m->isDown && m->oneShot);

        m = l.match (note (40, 100, 0)); assert (m && m->buttonIndex == 6 && m->isDown);
        m = l.match (note (40, 0, 0));   assert (m && ! m->isDown);

        m = l.match (pc (5, 0)); assert (m && m->buttonIndex == 7 && m->oneShot);
        assert (! l.match (pc (6, 0)).has_value());

        // single-press NOTE: note-off ignored
        l.setLearned (6, { PedalMsgType::Note, 40, 1 }, PedalBehaviour::SinglePerPress);
        assert (l.match (note (40, 100, 0)).has_value());
        assert (! l.match (note (40, 0, 0)).has_value());

        // unbound buttons match nothing
        auto fresh = PedalLayout::makeDefault();
        fresh.setNumButtons (5);
        assert (! fresh.match (cc (0, 127, 0)).has_value());
    }

    // --- MIDI -> raw message normalisation ---
    {
        auto n = parsePedalMidiMessage (juce::MidiMessage::noteOn (3, 60, (juce::uint8) 90));
        assert (n && n->type == PedalMsgType::Note && n->channel == 3 && n->number == 60 && n->value > 0);
        auto off = parsePedalMidiMessage (juce::MidiMessage::noteOff (3, 60));
        assert (off && off->type == PedalMsgType::Note && off->value == 0);
        auto vel0 = parsePedalMidiMessage (juce::MidiMessage::noteOn (3, 60, (juce::uint8) 0));
        assert (vel0 && vel0->value == 0);
        auto p = parsePedalMidiMessage (juce::MidiMessage::programChange (2, 7));
        assert (p && p->type == PedalMsgType::ProgramChange && p->number == 7 && p->channel == 2);
        assert (! parsePedalMidiMessage (juce::MidiMessage::pitchWheel (1, 8192)).has_value());
    }

    // --- Learner: momentary CC (127 then 0) ---
    {
        PedalLearner L; L.start (0);
        assert (L.phase() == PedalLearner::Phase::WaitingForPress && L.isActive());
        L.feed (cc (40, 127, 100));
        assert (L.phase() == PedalLearner::Phase::Capturing);
        L.feed (cc (99, 5, 200));        // unrelated noise ignored
        L.feed (cc (40, 0, 900));
        assert (L.phase() == PedalLearner::Phase::Done);
        auto r = *L.result();
        assert (r.behaviour == PedalBehaviour::Momentary);
        assert (r.binding == (PedalBinding { PedalMsgType::ControlChange, 40, 1 }));
    }

    // --- Learner: momentary note ---
    {
        PedalLearner L; L.start (0);
        L.feed (note (60, 100, 10)); L.feed (note (60, 0, 800));
        assert (L.phase() == PedalLearner::Phase::Done && L.result()->behaviour == PedalBehaviour::Momentary);
    }

    // --- Learner: note-on only -> single press after the capture window ---
    {
        PedalLearner L; L.start (0);
        L.feed (note (60, 100, 10));
        L.tick (10 + PedalLearner::CAPTURE_WINDOW_MS - 1);
        assert (L.phase() == PedalLearner::Phase::Capturing);
        L.tick (10 + PedalLearner::CAPTURE_WINDOW_MS);
        assert (L.phase() == PedalLearner::Phase::Done && L.result()->behaviour == PedalBehaviour::SinglePerPress);
    }

    // --- Learner: program change -> single press immediately ---
    {
        PedalLearner L; L.start (0);
        L.feed (pc (12, 50, 4));
        assert (L.phase() == PedalLearner::Phase::Done);
        assert (L.result()->behaviour == PedalBehaviour::SinglePerPress);
        assert (L.result()->binding.channel == 4 && L.result()->binding.number == 12);
    }

    // --- Learner: latching (lone 127, second press sends 0) ---
    {
        PedalLearner L; L.start (0);
        L.feed (cc (50, 127, 100));
        L.tick (100 + PedalLearner::CAPTURE_WINDOW_MS);
        assert (L.phase() == PedalLearner::Phase::ConfirmPress);
        assert (L.prompt().find ("once more") != std::string::npos);
        L.feed (cc (50, 0, 4000));                       // alternating value (or a late release)
        assert (L.phase() == PedalLearner::Phase::ConfirmPress);
        L.feed (cc (50, 127, 6000));                     // third press, again one message
        L.tick (6000 + PedalLearner::RELEASE_WINDOW_MS); // no release followed
        assert (L.phase() == PedalLearner::Phase::Done && L.result()->behaviour == PedalBehaviour::LatchingToggle);
    }

    // --- Learner: single press (lone 127, second press 127 again) ---
    {
        PedalLearner L; L.start (0);
        L.feed (cc (50, 127, 100));
        L.tick (100 + PedalLearner::CAPTURE_WINDOW_MS);
        L.feed (cc (50, 127, 4000));
        assert (L.phase() == PedalLearner::Phase::Done && L.result()->behaviour == PedalBehaviour::SinglePerPress);
    }

    // --- Learner: slow-held momentary (release arrives after the capture window) ---
    {
        PedalLearner L; L.start (0);
        L.feed (cc (50, 127, 100));
        L.tick (100 + PedalLearner::CAPTURE_WINDOW_MS);              // still held
        assert (L.phase() == PedalLearner::Phase::ConfirmPress);
        L.feed (cc (50, 0, 4500));                                   // late release: ambiguous, not latching yet
        assert (L.phase() == PedalLearner::Phase::ConfirmPress);
        L.feed (cc (50, 127, 6000));                                 // asked to press once more
        L.feed (cc (50, 0, 6200));                                   // ...which releases
        assert (L.phase() == PedalLearner::Phase::Done && L.result()->behaviour == PedalBehaviour::Momentary);

        // confirm step 1 with no further press fails rather than guessing
        PedalLearner F; F.start (0);
        F.feed (cc (50, 127, 100));
        F.tick (100 + PedalLearner::CAPTURE_WINDOW_MS);
        F.feed (cc (50, 0, 4500));
        F.tick (4500 + PedalLearner::CONFIRM_TIMEOUT_MS);
        assert (F.phase() == PedalLearner::Phase::Failed);
    }

    // --- Load validation: version, tracks, duplicate bindings ---
    {
        auto l = PedalLayout::makeDefault();
        auto json = l.toJson();
        std::string bad = json;
        bad.replace (bad.find ("\"version\": 1"), 12, "\"version\": 2");
        assert (! PedalLayout::fromJson (bad).has_value());

        auto t = PedalLayout::makeDefault();
        t.button (0).tap = { PedalActionId::TrackCycle, 9 };
        auto back = PedalLayout::fromJson (t.toJson());
        assert (back && back->button (0).tap.id == PedalActionId::None);

        auto d = PedalLayout::makeDefault();
        d.button (2).binding = d.button (1).binding;
        auto loaded = PedalLayout::fromJson (d.toJson());
        assert (loaded && loaded->button (1).bound && ! loaded->button (2).bound);
    }

    // --- Hold / DoubleTap / None fallbacks resolve per layout ---
    {
        auto l = PedalLayout::makeDefault();
        // Hold present for momentary, gone for single-press
        assert (l.button (1).actionFor (PedalGesture::Hold).id == PedalActionId::TrackClear);
        l.button (1).hold = {};
        assert (l.button (1).actionFor (PedalGesture::Hold).id == PedalActionId::None);
        // DoubleTap None: layout reports None; the controller then falls back to the Tap action
        l.button (1).doubleTap = {};
        assert (l.button (1).actionFor (PedalGesture::DoubleTap).id == PedalActionId::None);
        assert (l.button (1).actionFor (PedalGesture::Tap).id == PedalActionId::TrackCycle);
        // changing a gesture's action doesn't touch the others
        l.button (1).setAction (PedalGesture::DoubleTap, { PedalActionId::StopAll, 0 });
        assert (l.button (1).actionFor (PedalGesture::DoubleTap).id == PedalActionId::StopAll);
        assert (l.button (1).actionFor (PedalGesture::Tap).id == PedalActionId::TrackCycle);
    }

    // --- Learner: no second press -> conservative SinglePerPress ---
    {
        PedalLearner L; L.start (0);
        L.feed (cc (50, 127, 100));
        L.tick (100 + PedalLearner::CAPTURE_WINDOW_MS);
        L.tick (100 + PedalLearner::CAPTURE_WINDOW_MS + PedalLearner::CONFIRM_TIMEOUT_MS);
        assert (L.phase() == PedalLearner::Phase::Done && L.result()->behaviour == PedalBehaviour::SinglePerPress);
    }

    // --- Learner: timeout, cancel, device loss ---
    {
        PedalLearner L; L.start (1000);
        L.tick (1000 + PedalLearner::NO_MESSAGE_TIMEOUT_MS - 1);
        assert (L.phase() == PedalLearner::Phase::WaitingForPress);
        L.tick (1000 + PedalLearner::NO_MESSAGE_TIMEOUT_MS);
        assert (L.phase() == PedalLearner::Phase::Failed && ! L.failureReason().empty());
        assert (! L.result().has_value());

        PedalLearner C; C.start (0);
        C.feed (cc (1, 127, 5));
        C.cancel();
        assert (C.phase() == PedalLearner::Phase::Idle && ! C.isActive() && ! C.result().has_value());
        C.feed (cc (1, 0, 6));   // ignored when idle
        assert (C.phase() == PedalLearner::Phase::Idle);

        PedalLearner D; D.start (0);
        D.feed (cc (1, 127, 5));
        D.abort ("MIDI device disconnected");
        assert (D.phase() == PedalLearner::Phase::Failed && D.failureReason() == "MIDI device disconnected");
        D.feed (cc (1, 0, 6));
        assert (D.phase() == PedalLearner::Phase::Failed);

        PedalLearner E; E.start (0);
        E.feed (note (60, 0, 5));   // stray note-off does not start a capture
        assert (E.phase() == PedalLearner::Phase::WaitingForPress);
    }

    // --- Single-press buttons: DoubleTap works from press timing alone (synthetic press+release) ---
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer rec { 600, 300 };
        rec.setGestureCallback ([&] (PedalGesture g) { fired.push_back (g); });
        rec.onPress (0);   rec.onRelease (0);     // oneShot: release synthesised immediately
        rec.onPress (150); rec.onRelease (150);
        rec.poll (5000, false);                   // never "held": physicallyDown stays false
        assert (fired.size() == 2 && fired[0] == PedalGesture::Tap && fired[1] == PedalGesture::DoubleTap);
    }

    return 0;
}
