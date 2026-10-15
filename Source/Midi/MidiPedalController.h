#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <array>
#include <atomic>
#include <memory>
#include <vector>

#include "PedalGestureRecognizer.h"
#include "PedalScheme.h"
#include "PedalConfig.h"

/**
    MidiPedalController - listens for MIDI Control Change messages from a
    4-button foot pedal (see PedalConfig for the wire format) and turns
    them into Tap / Hold / DoubleTap gestures per button, routed through a
    PedalScheme to decide what each gesture means, and reported to a
    Listener.

    Threading: handleIncomingMidiMessage fires on JUCE's MIDI thread. It
    does the minimum work there and hops to the message thread via
    MessageManager::callAsync before touching any gesture-recognizer state
    or calling the Listener -- everything past that point runs on the
    message thread, same as mouse/keyboard input. See CODEMAP.md 5.

    Device handling: enables and listens to every MIDI input device
    available, via the shared AudioDeviceManager (the same one AudioEngine
    uses for audio I/O). Hot-plug is handled: a MidiDeviceListConnection
    (message thread) re-syncs on every device-list change, adding new devices
    and dropping vanished ones without duplicating callbacks. Every
    enabled device is filtered only by channel/CC (see PedalConfig), not by
    device identity -- this assumes the pedal is the only MIDI gear
    connected. CC 32-35 collide with standardized Bank Select LSB and
    Mod/Breath/Foot-controller LSB, so a second MIDI device on the same
    channel could unintentionally trigger pedal actions (e.g. on a patch
    change).
*/
class MidiPedalController : private juce::MidiInputCallback,
                            private juce::ChangeListener,
                            private juce::Timer
{
public:
    class Listener
    {
    public:
        virtual ~Listener() = default;

        /** Fired immediately on press-down (act-on-press). */
        virtual void onPedalTap (int trackIndex) = 0;
        virtual void onPedalHold (int trackIndex) = 0;
        /** Second press within PedalConfig::DOUBLE_TAP_WINDOW_MS; arrives
            INSTEAD of a second onPedalTap, after the first Tap already took
            effect -- the listener must revert/adapt that effect. */
        virtual void onPedalDoubleTap (int trackIndex) = 0;
    };

    /**
        deviceManager: the shared AudioDeviceManager (AudioEngine::getDeviceManager())
            used to enable and receive MIDI input.
        scheme: decides what each button's gestures mean. Must outlive this object.
        listener: receives resolved actions. Must outlive this object.
    */
    MidiPedalController (juce::AudioDeviceManager& deviceManager,
                         PedalScheme& scheme,
                         Listener& listener);
    ~MidiPedalController() override;

    /**
        Enable every currently-available MIDI input device and begin
        listening. Call once, after construction, from the message thread.
    */
    void start();

private:
    void handleIncomingMidiMessage (juce::MidiInput* source, const juce::MidiMessage& message) override;
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void handleButtonEvent (int buttonIndex, bool isDown, int64_t arrivalMs);
    void syncMidiDevices (bool retryFailedOpens);

    juce::AudioDeviceManager& deviceManager;
    PedalScheme& scheme;
    Listener& listener;

    std::array<std::unique_ptr<PedalGestureRecognizer>, PedalConfig::NUM_BUTTONS> recognizers;
    // Physical button state, written on the MIDI thread the moment a message
    // arrives (releases reach the recognizer only after a callAsync hop). poll()
    // only fires Hold while this is still true, so a press released just under
    // the threshold can't be cleared by a poll that runs before its release event.
    std::array<std::atomic<bool>, PedalConfig::NUM_BUTTONS> physicallyDown {};
    std::vector<juce::String> enabledDeviceIdentifiers;
    std::vector<juce::String> failedOpenIdentifiers;   // skipped until the MIDI device list changes
    juce::MidiDeviceListConnection midiListConnection;

    JUCE_DECLARE_WEAK_REFERENCEABLE (MidiPedalController)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiPedalController)
};
