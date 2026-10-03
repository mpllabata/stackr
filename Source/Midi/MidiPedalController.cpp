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
            PedalConfig::DOUBLE_TAP_WINDOW_MS,
            [this, i]()
            {
                return listener.pedalShouldDisambiguateTap (scheme.trackForDisambiguation (i));
            });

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
    syncMidiDevices();

    // Hot-plug: the pedal can re-enumerate (new identifier / reappear). The
    // callback fires on the message thread; the weak reference guards against
    // a late callback after destruction.
    midiListConnection = juce::MidiDeviceListConnection::make ([weak = juce::WeakReference<MidiPedalController> (this)]
    {
        if (auto* self = weak.get())
            self->syncMidiDevices();
    });

    // Any AudioDeviceManager change (e.g. AudioEngine re-opening the saved
    // interface, which drops MIDI inputs) re-syncs; idempotent, converges.
    deviceManager.addChangeListener (this);

    startTimerHz (30);
}

void MidiPedalController::changeListenerCallback (juce::ChangeBroadcaster*)
{
    syncMidiDevices();
}

void MidiPedalController::syncMidiDevices()
{
    const auto available = juce::MidiInput::getAvailableDevices();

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
            it = enabledDeviceIdentifiers.erase (it);
        }
        else
            ++it;
    }

    // Enable + listen to new devices; never add a callback twice. Known devices
    // are re-enabled if something else closed them (AudioEngine's hot-plug
    // re-open goes through initialiseFromXML, which clears enabled MIDI inputs).
    for (auto& device : available)
    {
        deviceManager.setMidiInputDeviceEnabled (device.identifier, true); // no-op if already enabled

        if (std::find (enabledDeviceIdentifiers.begin(), enabledDeviceIdentifiers.end(), device.identifier)
                != enabledDeviceIdentifiers.end())
            continue;

        deviceManager.addMidiInputDeviceCallback (device.identifier, this);
        enabledDeviceIdentifiers.push_back (device.identifier);
    }
}

void MidiPedalController::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    const auto event = parsePedalMidiMessage (message);
    if (! event.has_value())
        return;

    const int buttonIndex = event->buttonIndex;
    const bool isDown = event->isDown;

    juce::WeakReference<MidiPedalController> safeThis (this);
    juce::MessageManager::callAsync ([safeThis, buttonIndex, isDown]()
    {
        if (auto* self = safeThis.get())
            self->handleButtonEvent (buttonIndex, isDown);
    });
}

void MidiPedalController::handleButtonEvent (int buttonIndex, bool isDown)
{
    const auto nowMs = static_cast<int64_t> (juce::Time::getMillisecondCounter());
    if (isDown)
        recognizers[buttonIndex]->onPress (nowMs);
    else
        recognizers[buttonIndex]->onRelease (nowMs);
}

void MidiPedalController::timerCallback()
{
    const auto nowMs = static_cast<int64_t> (juce::Time::getMillisecondCounter());
    for (auto& recognizer : recognizers)
        recognizer->poll (nowMs);
}
