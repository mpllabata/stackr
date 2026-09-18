#include "../Source/Midi/PedalGestureRecognizer.h"
#include "../Source/Midi/PedalScheme.h"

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

    return 0;
}
