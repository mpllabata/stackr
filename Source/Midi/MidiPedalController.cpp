#include <algorithm>
#include "MidiPedalController.h"
#include "PedalMidiParser.h"

MidiPedalController::MidiPedalController (juce::AudioDeviceManager& deviceManagerIn,
                                          PedalScheme& schemeIn,
                                          Listener& listenerIn)
    : deviceManager (deviceManagerIn), scheme (schemeIn), listener (listenerIn)
{
    for (int i = 0; i < PedalConfig::NUM_BUTTONS; ++i)
    {
        recognizers[i] = std::make_unique<PedalGestureRecognizer> (
            PedalConfig::HOLD_THRESHOLD_MS,
            PedalConfig::DOUBLE_TAP_WINDOW_MS);

        recognizers[i]->setGestureCallback ([this, i] (PedalGesture gesture)
        {
            const auto action = scheme.resolve (i, gesture);
            switch (action.gesture)
            {
                case PedalGesture::Tap:       listener.onPedalTap (action.trackIndex); break;
                case PedalGesture::Hold:      listener.onPedalHold (action.trackIndex); break;
                case PedalGesture::DoubleTap: listener.onPedalDoubleTap (action.trackIndex); break;
            }
        });
    }
}

MidiPedalController::~MidiPedalController()
{
    masterReference.clear();
    stopTimer();
    deviceManager.removeChangeListener (this);
    midiListConnection.reset();
    for (auto& identifier : enabledDeviceIdentifiers)
        deviceManager.removeMidiInputDeviceCallback (identifier, this);
}

void MidiPedalController::start()
{
    syncMidiDevices (true);

    // Hot-plug: the pedal can re-enumerate (new identifier / reappear). The
    // callback fires on the message thread; the weak reference guards against
    // a late callback after destruction.
    midiListConnection = juce::MidiDeviceListConnection::make ([weak = juce::WeakReference<MidiPedalController> (this)]
    {
        if (auto* self = weak.get())
            self->syncMidiDevices (true);
    });

    // Any AudioDeviceManager change (e.g. AudioEngine re-opening the saved
    // interface, which drops MIDI inputs) re-syncs; idempotent, converges.
    deviceManager.addChangeListener (this);

    startTimerHz (PedalConfig::POLL_HZ);
}

void MidiPedalController::changeListenerCallback (juce::ChangeBroadcaster*)
{
    // Don't retry inputs that failed to open: a failed enable itself sends a
    // change message, which would otherwise loop back here forever.
    syncMidiDevices (false);
}

void MidiPedalController::syncMidiDevices (bool retryFailedOpens)
{
    const auto available = juce::MidiInput::getAvailableDevices();

    if (retryFailedOpens)
        failedOpenIdentifiers.clear();

    // Drop callbacks for devices that vanished (so a re-enumerated device is re-added cleanly).
    for (auto it = enabledDeviceIdentifiers.begin(); it != enabledDeviceIdentifiers.end();)
    {
        const bool stillThere = std::any_of (available.begin(), available.end(),
                                             [&] (const juce::MidiDeviceInfo& d) { return d.identifier == *it; });
        if (! stillThere)
        {
            deviceManager.removeMidiInputDeviceCallback (*it, this);
            // JUCE keeps a stale MidiInput in enabledMidiInputs; disable it so
            // a re-appearing identifier is genuinely re-opened.
            deviceManager.setMidiInputDeviceEnabled (*it, false);
            for (auto& recognizer : recognizers)
                recognizer->reset();   // no release will arrive from a dead device
            for (auto& down : physicallyDown)
                down.store (false, std::memory_order_release);
            it = enabledDeviceIdentifiers.erase (it);
        }
        else
            ++it;
    }

    // Enable + listen to every available device; never add a callback twice.
    // Known devices are re-enabled if something else closed them (AudioEngine's
    // hot-plug re-open goes through initialiseFromXML, which clears enabled MIDI
    // inputs). Only call setMidiInputDeviceEnabled when the input is actually
    // closed: it sends a change message whenever it is asked to change state,
    // even if the open fails. Inputs that fail to open are skipped until the
    // MIDI device list changes, so a busy device can't cause a change-message loop.
    for (auto& device : available)
    {
        const auto& id = device.identifier;
        const bool previouslyFailed = std::find (failedOpenIdentifiers.begin(), failedOpenIdentifiers.end(), id)
                                          != failedOpenIdentifiers.end();

        if (! deviceManager.isMidiInputDeviceEnabled (id) && ! previouslyFailed)
        {
            deviceManager.setMidiInputDeviceEnabled (id, true);

            if (! deviceManager.isMidiInputDeviceEnabled (id))
                failedOpenIdentifiers.push_back (id);
        }

        // JUCE only registers callbacks for open inputs, so a closed device is
        // not recorded here; a later sync adds the callback once it opens.
        if (! deviceManager.isMidiInputDeviceEnabled (id))
            continue;

        if (std::find (enabledDeviceIdentifiers.begin(), enabledDeviceIdentifiers.end(), id)
                != enabledDeviceIdentifiers.end())
            continue;

        deviceManager.addMidiInputDeviceCallback (id, this);
        enabledDeviceIdentifiers.push_back (id);
    }
}

void MidiPedalController::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    const auto event = parsePedalMidiMessage (message);
    if (! event.has_value())
        return;

    const int buttonIndex = event->buttonIndex;
    const bool isDown = event->isDown;

    physicallyDown[(size_t) buttonIndex].store (isDown, std::memory_order_release);

    // Timestamp NOW, at MIDI arrival, not after the callAsync hop: gesture
    // timing (double-tap window, hold) must not include message-thread latency.
    // Same clock as timerCallback()'s poll time.
    const auto arrivalMs = static_cast<int64_t> (juce::Time::getMillisecondCounterHiRes());

    juce::WeakReference<MidiPedalController> safeThis (this);
    juce::MessageManager::callAsync ([safeThis, buttonIndex, isDown, arrivalMs]()
    {
        if (auto* self = safeThis.get())
            self->handleButtonEvent (buttonIndex, isDown, arrivalMs);
    });
}

void MidiPedalController::handleButtonEvent (int buttonIndex, bool isDown, int64_t arrivalMs)
{
    if (isDown)
        recognizers[buttonIndex]->onPress (arrivalMs);
    else
        recognizers[buttonIndex]->onRelease (arrivalMs);
}

void MidiPedalController::timerCallback()
{
    const auto nowMs = static_cast<int64_t> (juce::Time::getMillisecondCounterHiRes());
    for (size_t i = 0; i < recognizers.size(); ++i)
        recognizers[i]->poll (nowMs, physicallyDown[i].load (std::memory_order_acquire));
}
