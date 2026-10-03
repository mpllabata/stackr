#include "../Source/Midi/PedalGestureRecognizer.h"
#include "../Source/Midi/PedalScheme.h"
#include "../Source/Midi/PedalConfig.h"
#include "../Source/Midi/PedalMidiParser.h"

#include <cassert>
#include <vector>

int main()
{
    // --- Plain tap when disambiguation is off: fires immediately on release ---
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer recognizer (600, 250, []() { return false; });
        recognizer.setGestureCallback ([&fired] (PedalGesture g) { fired.push_back (g); });

        recognizer.onPress (0);
        recognizer.onRelease (50);

        assert (fired.size() == 1);
        assert (fired[0] == PedalGesture::Tap);
    }

    // --- Hold fires once the press has been held past the threshold ---
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer recognizer (600, 250, []() { return false; });
        recognizer.setGestureCallback ([&fired] (PedalGesture g) { fired.push_back (g); });

        recognizer.onPress (0);
        recognizer.poll (300);   // not yet at threshold
        assert (fired.empty());
        recognizer.poll (600);   // at threshold: Hold fires
        assert (fired.size() == 1);
        assert (fired[0] == PedalGesture::Hold);

        recognizer.poll (900);   // still held: must not fire again
        assert (fired.size() == 1);

        recognizer.onRelease (950); // release after Hold: no extra dispatch
        assert (fired.size() == 1);
    }

    // --- Disambiguation on, no second press: Tap fires after the window elapses ---
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer recognizer (600, 250, []() { return true; });
        recognizer.setGestureCallback ([&fired] (PedalGesture g) { fired.push_back (g); });

        recognizer.onPress (0);
        recognizer.onRelease (50);
        assert (fired.empty()); // waiting to see if a second press arrives

        recognizer.poll (200);  // still inside the 250ms window from release (50)
        assert (fired.empty());

        recognizer.poll (400);  // 400 - 50 = 350 > 250: window elapsed
        assert (fired.size() == 1);
        assert (fired[0] == PedalGesture::Tap);
    }

    // --- Disambiguation on, second press within the window: DoubleTap fires on press-down ---
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer recognizer (600, 250, []() { return true; });
        recognizer.setGestureCallback ([&fired] (PedalGesture g) { fired.push_back (g); });

        recognizer.onPress (0);
        recognizer.onRelease (50);
        recognizer.onPress (150);   // 150 - 50 = 100 <= 250: second tap in time
        assert (fired.size() == 1);
        assert (fired[0] == PedalGesture::DoubleTap);

        recognizer.onRelease (180); // release of the second press: no extra dispatch
        assert (fired.size() == 1);

        recognizer.poll (2000);     // long after: nothing pending, no spurious dispatch
        assert (fired.size() == 1);
    }

    // --- Disambiguation on, two taps far apart: two separate Taps, not a DoubleTap ---
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer recognizer (600, 250, []() { return true; });
        recognizer.setGestureCallback ([&fired] (PedalGesture g) { fired.push_back (g); });

        recognizer.onPress (0);
        recognizer.onRelease (50);
        recognizer.poll (400);      // window elapses: first Tap
        assert (fired.size() == 1);
        assert (fired[0] == PedalGesture::Tap);

        recognizer.onPress (1000);
        recognizer.onRelease (1050);
        recognizer.poll (1400);     // window elapses again: second Tap
        assert (fired.size() == 2);
        assert (fired[1] == PedalGesture::Tap);
    }

    // --- PerTrackScheme: button N always targets track N ---
    {
        PerTrackScheme scheme;

        assert (scheme.trackForDisambiguation (0) == 0);
        assert (scheme.trackForDisambiguation (3) == 3);

        auto tap = scheme.resolve (2, PedalGesture::Tap);
        assert (tap.gesture == PedalGesture::Tap);
        assert (tap.trackIndex == 2);

        auto hold = scheme.resolve (1, PedalGesture::Hold);
        assert (hold.gesture == PedalGesture::Hold);
        assert (hold.trackIndex == 1);

        auto doubleTap = scheme.resolve (3, PedalGesture::DoubleTap);
        assert (doubleTap.gesture == PedalGesture::DoubleTap);
        assert (doubleTap.trackIndex == 3);
    }

    // --- parsePedalMidiMessage: mapped CC on the configured channel -> button event ---
    {
        auto down = juce::MidiMessage::controllerEvent (PedalConfig::MIDI_CHANNEL, PedalConfig::CC_BASE + 2, 127);
        auto parsedDown = parsePedalMidiMessage (down);
        assert (parsedDown.has_value());
        assert (parsedDown->buttonIndex == 2);
        assert (parsedDown->isDown == true);

        auto up = juce::MidiMessage::controllerEvent (PedalConfig::MIDI_CHANNEL, PedalConfig::CC_BASE + 2, 0);
        auto parsedUp = parsePedalMidiMessage (up);
        assert (parsedUp.has_value());
        assert (parsedUp->buttonIndex == 2);
        assert (parsedUp->isDown == false);
    }

    // --- parsePedalMidiMessage: wrong channel or unmapped CC -> nullopt ---
    {
        auto wrongChannel = juce::MidiMessage::controllerEvent (2, PedalConfig::CC_BASE, 127);
        assert (! parsePedalMidiMessage (wrongChannel).has_value());

        auto unmappedCC = juce::MidiMessage::controllerEvent (PedalConfig::MIDI_CHANNEL, PedalConfig::CC_BASE + 10, 127);
        assert (! parsePedalMidiMessage (unmappedCC).has_value());

        auto notController = juce::MidiMessage::noteOn (PedalConfig::MIDI_CHANNEL, 60, (juce::uint8) 100);
        assert (! parsePedalMidiMessage (notController).has_value());
    }

    // --- Disambiguation on, a late press after the window already expired: the
    // pending Tap is flushed immediately rather than silently dropped ---
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer recognizer (600, 250, []() { return true; });
        recognizer.setGestureCallback ([&fired] (PedalGesture g) { fired.push_back (g); });

        recognizer.onPress (0);
        recognizer.onRelease (50);
        assert (fired.empty()); // waiting to see if a second press arrives

        // No poll() call here -- the window (50 + 250 = 300) has already
        // passed by the time this press arrives at 1000, but nothing has
        // resolved it yet. onPress must flush the pending Tap itself.
        recognizer.onPress (1000);
        assert (fired.size() == 1);
        assert (fired[0] == PedalGesture::Tap);

        // The new press (at 1000) should behave like a normal fresh press,
        // not be corrupted by the flush.
        recognizer.onRelease (1050);
        recognizer.poll (1400);
        assert (fired.size() == 2);
        assert (fired[1] == PedalGesture::Tap);
    }

    // --- reset() drops a held press: no Hold fires, next press is fresh ---
    {
        std::vector<PedalGesture> fired;
        PedalGestureRecognizer recognizer (600, 250, []() { return false; });
        recognizer.setGestureCallback ([&fired] (PedalGesture g) { fired.push_back (g); });

        recognizer.onPress (0);
        recognizer.reset();
        recognizer.poll (1000);
        assert (fired.empty());

        recognizer.onPress (2000);
        recognizer.onRelease (2050);
        assert (fired.size() == 1);
        assert (fired[0] == PedalGesture::Tap);
    }

    return 0;
}
