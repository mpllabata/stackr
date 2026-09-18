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
    for (auto& identifier : enabledDeviceIdentifiers)
        deviceManager.removeMidiInputDeviceCallback (identifier, this);
}

void MidiPedalController::start()
{
    for (auto& device : juce::MidiInput::getAvailableDevices())
    {
        deviceManager.setMidiInputDeviceEnabled (device.identifier, true);
        deviceManager.addMidiInputDeviceCallback (device.identifier, this);
        enabledDeviceIdentifiers.push_back (device.identifier);
    }

    startTimerHz (30);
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
