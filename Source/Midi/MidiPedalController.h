#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <array>
#include <functional>
#include <atomic>
#include <memory>
#include <vector>

#include "PedalGestureRecognizer.h"
#include "PedalLayout.h"
#include "PedalActions.h"
#include "PedalConfig.h"

/**
    MidiPedalController - listens for MIDI from a foot pedal, matches it
    against the active PedalLayout (learned CC / Note / Program Change
    bindings, 1-8 buttons), turns it into Tap / Hold / DoubleTap gestures per
    button, resolves each gesture to the action the layout assigns, and
    reports it to a Listener.

    Layout: an immutable std::shared_ptr<const PedalLayout> swapped atomically
    by setLayout() (message thread). The MIDI thread takes a snapshot per
    message; events carry a generation number so ones queued under an older
    layout are dropped on the message thread. Nothing here touches the audio
    thread.

    Learn mode (startLearning): the MIDI thread forwards raw messages to the
    learn callback on the message thread INSTEAD of the gesture path, so
    learning never triggers looper actions.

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
    enabled device is filtered only by the layout's bindings, not by device
    identity -- this assumes the pedal is the only MIDI gear connected. The
    default CC 32-35 collide with standardized Bank Select LSB and
    Mod/Breath/Foot-controller LSB, so a second MIDI device on the same
    channel could unintentionally trigger pedal actions.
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

        /** A gesture resolved to a non-None action (message thread). Tap fires on
            press-down (act-on-press). DoubleTap arrives INSTEAD of a second Tap,
            after the first Tap already took effect -- the listener must
            revert/adapt that effect (see PedalDoubleTapPlan). */
        virtual void onPedalAction (const PedalActionRef& action, PedalGesture gesture, int buttonIndex) = 0;
    };

    /**
        deviceManager: the shared AudioDeviceManager (AudioEngine::getDeviceManager())
            used to enable and receive MIDI input.
        layout: initial mapping (see setLayout).
        listener: receives resolved actions. Must outlive this object.
    */
    MidiPedalController (juce::AudioDeviceManager& deviceManager,
                         std::shared_ptr<const PedalLayout> layout,
                         Listener& listener);
    ~MidiPedalController() override;

    /**
        Enable every currently-available MIDI input device and begin
        listening. Call once, after construction, from the message thread.
    */
    void start();

    /** Swap in a new layout (message thread). Resets in-flight gestures and
        invalidates events still queued from the old layout. */
    void setLayout (std::shared_ptr<const PedalLayout> newLayout);
    std::shared_ptr<const PedalLayout> getLayout() const;

    /** Enter learn mode (message thread): raw messages go to onMessage instead of
        being acted on. onDeviceLost fires if a MIDI input vanishes meanwhile. */
    void startLearning (std::function<void (const PedalRawMessage&)> onMessage,
                        std::function<void()> onDeviceLost);
    void stopLearning();
    bool isLearning() const noexcept { return learning.load (std::memory_order_acquire); }

private:
    void handleIncomingMidiMessage (juce::MidiInput* source, const juce::MidiMessage& message) override;
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void handleButtonEvent (int buttonIndex, bool isDown, bool oneShot, uint32_t generation, int64_t arrivalMs);
    void resetGestureState();
    void syncMidiDevices (bool retryFailedOpens);

    juce::AudioDeviceManager& deviceManager;
    Listener& listener;

    // Accessed only through std::atomic_load / std::atomic_store.
    std::shared_ptr<const PedalLayout> layout;
    std::atomic<uint32_t> layoutGeneration { 0 };

    std::atomic<bool> learning { false };
    std::function<void (const PedalRawMessage&)> learnMessageCallback;   // message thread only
    std::function<void()> learnDeviceLostCallback;                       // message thread only

    std::array<std::unique_ptr<PedalGestureRecognizer>, PedalLayout::MAX_BUTTONS> recognizers;
    // Physical button state, written on the MIDI thread the moment a message
    // arrives (releases reach the recognizer only after a callAsync hop). poll()
    // only fires Hold while this is still true, so a press released just under
    // the threshold can't be cleared by a poll that runs before its release event.
    std::array<std::atomic<bool>, PedalLayout::MAX_BUTTONS> physicallyDown {};
    std::vector<juce::String> enabledDeviceIdentifiers;
    std::vector<juce::String> failedOpenIdentifiers;   // skipped until the MIDI device list changes
    juce::MidiDeviceListConnection midiListConnection;

    JUCE_DECLARE_WEAK_REFERENCEABLE (MidiPedalController)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MidiPedalController)
};
