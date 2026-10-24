#include "../Source/Midi/PedalGestureRecognizer.h"
#include "../Source/Midi/PedalLayout.h"
#include "../Source/Midi/PedalConfig.h"
#include "../Source/Midi/PedalMidiParser.h"
#include "../Source/Midi/PedalDoubleTapPlan.h"

#include <cassert>
#include <vector>

int main()
{
    // Helper: recognizer wired to a gesture log (act-on-press, 600 ms hold, 300 ms window)
    struct Rig
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer recognizer { 600, 300 };
        Rig() { recognizer.setGestureCallback ([this] (PedalGesture g) { fired.push_back (g); }); }
    };

    // --- Tap fires on PRESS, immediately; release dispatches nothing ---
    {
        Rig r;
        r.recognizer.onPress (0);
        assert (r.fired.size() == 1 && r.fired[0] == PedalGesture::Tap);
        r.recognizer.onRelease (50);
        r.recognizer.poll (5000);
        assert (r.fired.size() == 1);
    }

    // --- Hold fires once after the threshold; the press's Tap already fired ---
    {
        Rig r;
        r.recognizer.onPress (0);
        r.recognizer.poll (300);
        assert (r.fired.size() == 1);              // just the Tap
        r.recognizer.poll (600);
        assert (r.fired.size() == 2 && r.fired[1] == PedalGesture::Hold);
        r.recognizer.poll (900);                   // no repeat
        r.recognizer.onRelease (950);              // release after Hold: nothing
        assert (r.fired.size() == 2);
    }

    // --- Press physically released before the threshold: a poll that runs before
    // the queued onRelease must not fire Hold ---
    {
        Rig r;
        r.recognizer.onPress (0);
        r.recognizer.poll (600, /*buttonStillDown*/false);
        assert (r.fired.size() == 1);              // only the Tap
        r.recognizer.onRelease (601);
        r.recognizer.poll (700, false);
        assert (r.fired.size() == 1);
    }

    // --- Short press never produces Hold, even if polled late after release ---
    {
        Rig r;
        r.recognizer.onPress (0);
        r.recognizer.onRelease (100);
        r.recognizer.poll (1000);
        assert (r.fired.size() == 1);
    }

    // --- Second press inside the press-to-press window -> DoubleTap, NOT a second Tap ---
    {
        Rig r;
        r.recognizer.onPress (0);
        r.recognizer.onRelease (50);
        r.recognizer.onPress (300);                // exactly at the window edge: still a double
        assert (r.fired.size() == 2);
        assert (r.fired[0] == PedalGesture::Tap);
        assert (r.fired[1] == PedalGesture::DoubleTap);
        r.recognizer.onRelease (350);
        r.recognizer.poll (2000);
        assert (r.fired.size() == 2);
    }

    // --- Outside the window -> two plain Taps ---
    {
        Rig r;
        r.recognizer.onPress (0);
        r.recognizer.onRelease (50);
        r.recognizer.onPress (301);
        r.recognizer.onRelease (350);
        assert (r.fired.size() == 2);
        assert (r.fired[0] == PedalGesture::Tap && r.fired[1] == PedalGesture::Tap);
    }

    // --- Window is press-to-press, not release-to-press (long first press) ---
    {
        Rig r;
        r.recognizer.onPress (0);
        r.recognizer.onRelease (250);
        r.recognizer.onPress (400);                // 400 from first press, 150 from release
        assert (r.fired.size() == 2 && r.fired[1] == PedalGesture::Tap);
    }

    // --- Third quick press after a DoubleTap starts afresh with a Tap ---
    {
        Rig r;
        r.recognizer.onPress (0);   r.recognizer.onRelease (30);
        r.recognizer.onPress (100); r.recognizer.onRelease (130);
        r.recognizer.onPress (200); r.recognizer.onRelease (230);
        assert (r.fired.size() == 3);
        assert (r.fired[0] == PedalGesture::Tap);
        assert (r.fired[1] == PedalGesture::DoubleTap);
        assert (r.fired[2] == PedalGesture::Tap);
    }

    // --- A Hold does not pair with the next press ---
    {
        Rig r;
        r.recognizer.onPress (0);
        r.recognizer.poll (600);                   // Hold
        r.recognizer.onRelease (650);
        r.recognizer.onPress (700);                // 700 > window anyway; use a tight hold to prove pairing is cleared
        assert (r.fired.back() == PedalGesture::Tap);

        Rig r2;
        PedalGestureRecognizer tight (100, 1000);  // hold at 100 ms, window 1000 ms
        std::vector<PedalGesture> f2;
        tight.setGestureCallback ([&f2] (PedalGesture g) { f2.push_back (g); });
        tight.onPress (0);
        tight.poll (100);                          // Hold
        tight.onRelease (150);
        tight.onPress (200);                       // inside window, but previous press was a Hold
        assert (f2.size() == 3 && f2[2] == PedalGesture::Tap);
    }

    // --- reset() drops a held press and forgets the last tap ---
    {
        Rig r;
        r.recognizer.onPress (0);
        r.recognizer.reset();
        r.recognizer.poll (1000);                  // no Hold
        assert (r.fired.size() == 1);              // only the original Tap

        r.recognizer.onPress (1100);               // fresh: Tap, not DoubleTap
        assert (r.fired.size() == 2 && r.fired[1] == PedalGesture::Tap);

        r.recognizer.reset();
        r.recognizer.onPress (1200);               // inside window of 1100 but reset in between
        assert (r.fired.size() == 3 && r.fired[2] == PedalGesture::Tap);
    }

    // --- Double-tap outcome table (state BEFORE the first tap) ---
    {
        using P = PedalDoubleTapPlan;
        auto e = P::forStateBeforeFirstTap (LoopState::Empty);
        assert (e.revert == P::Revert::CancelRecording && ! e.stopAfter);
        auto rec = P::forStateBeforeFirstTap (LoopState::Recording);
        assert (rec.revert == P::Revert::None && ! rec.stopAfter);
        auto p = P::forStateBeforeFirstTap (LoopState::Playing);
        assert (p.revert == P::Revert::CancelOverdub && p.stopAfter);
        auto o = P::forStateBeforeFirstTap (LoopState::Overdubbing);
        assert (o.revert == P::Revert::None && o.stopAfter);
        auto s = P::forStateBeforeFirstTap (LoopState::Stopped);
        assert (s.revert == P::Revert::None && s.stopAfter);
    }

    // --- Default layout reproduces the original hardcoded mapping ---
    {
        const auto layout = PedalLayout::makeDefault();
        assert (layout.numButtons() == PedalConfig::NUM_BUTTONS);
        for (int i = 0; i < layout.numButtons(); ++i)
        {
            const auto& b = layout.button (i);
            assert (b.bound && b.behaviour == PedalBehaviour::Momentary);
            assert (b.binding.type == PedalMsgType::ControlChange);
            assert (b.binding.number == PedalConfig::CC_BASE + i);
            assert (b.binding.channel == PedalConfig::MIDI_CHANNEL);
            assert (b.actionFor (PedalGesture::Tap)       == (PedalActionRef { PedalActionId::TrackCycle, i }));
            assert (b.actionFor (PedalGesture::Hold)      == (PedalActionRef { PedalActionId::TrackClear, i }));
            assert (b.actionFor (PedalGesture::DoubleTap) == (PedalActionRef { PedalActionId::TrackStop,  i }));
        }
    }

    // --- parse + default-layout match: mapped CC on the configured channel -> button event ---
    {
        const auto layout = PedalLayout::makeDefault();

        auto down = juce::MidiMessage::controllerEvent (PedalConfig::MIDI_CHANNEL, PedalConfig::CC_BASE + 2, 127);
        auto parsedDown = layout.match (*parsePedalMidiMessage (down));
        assert (parsedDown.has_value());
        assert (parsedDown->buttonIndex == 2);
        assert (parsedDown->isDown == true && ! parsedDown->oneShot);

        auto up = juce::MidiMessage::controllerEvent (PedalConfig::MIDI_CHANNEL, PedalConfig::CC_BASE + 2, 0);
        auto parsedUp = layout.match (*parsePedalMidiMessage (up));
        assert (parsedUp.has_value());
        assert (parsedUp->buttonIndex == 2);
        assert (parsedUp->isDown == false);
    }

    // --- wrong channel / unmapped CC / notes / PC -> no match on the default layout ---
    {
        const auto layout = PedalLayout::makeDefault();
        auto wrongChannel = juce::MidiMessage::controllerEvent (2, PedalConfig::CC_BASE, 127);
        assert (! layout.match (*parsePedalMidiMessage (wrongChannel)).has_value());

        auto unmappedCC = juce::MidiMessage::controllerEvent (PedalConfig::MIDI_CHANNEL, PedalConfig::CC_BASE + 10, 127);
        assert (! layout.match (*parsePedalMidiMessage (unmappedCC)).has_value());

        auto note = juce::MidiMessage::noteOn (PedalConfig::MIDI_CHANNEL, 60, (juce::uint8) 100);
        assert (! layout.match (*parsePedalMidiMessage (note)).has_value());

        auto pc = juce::MidiMessage::programChange (PedalConfig::MIDI_CHANNEL, 3);
        assert (! layout.match (*parsePedalMidiMessage (pc)).has_value());

        auto clock = juce::MidiMessage (0xF8);
        assert (! parsePedalMidiMessage (clock).has_value());
    }

    return 0;
}
