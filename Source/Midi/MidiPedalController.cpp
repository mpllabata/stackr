#include <algorithm>
#include "MidiPedalController.h"
#include "PedalMidiParser.h"
#include "PedalConfig.h"

MidiPedalController::MidiPedalController (juce::AudioDeviceManager& deviceManagerIn,
                                          std::shared_ptr<const PedalLayout> layoutIn,
                                          Listener& listenerIn)
    : deviceManager (deviceManagerIn), listener (listenerIn), layout (std::move (layoutIn))
{
    if (layout == nullptr)
        layout = std::make_shared<const PedalLayout> (PedalLayout::makeDefault());

    for (int i = 0; i < PedalLayout::MAX_BUTTONS; ++i)
    {
        recognizers[(size_t) i] = std::make_unique<PedalGestureRecognizer> (
            PedalConfig::HOLD_THRESHOLD_MS,
            PedalConfig::DOUBLE_TAP_WINDOW_MS);

        recognizers[(size_t) i]->setGestureCallback ([this, i] (PedalGesture gesture)
        {
            const auto current = getLayout();
            if (i >= current->numButtons())
                return;

            const auto& button = current->button (i);
            auto action = button.actionFor (gesture);

            // A DoubleTap with nothing assigned must not swallow the second press:
            // behave as the plain Tap the user would otherwise have got.
            if (gesture == PedalGesture::DoubleTap && action.id == PedalActionId::None)
            {
                gesture = PedalGesture::Tap;
                action = button.actionFor (gesture);
            }

            if (action.id != PedalActionId::None)
                listener.onPedalAction (action, gesture, i);
        });
    }
}

std::shared_ptr<const PedalLayout> MidiPedalController::getLayout() const
{
    return std::atomic_load (&layout);
}

void MidiPedalController::resetGestureState()
{
    for (auto& recognizer : recognizers)
        recognizer->reset();
    for (auto& down : physicallyDown)
        down.store (false, std::memory_order_release);
}

void MidiPedalController::setLayout (std::shared_ptr<const PedalLayout> newLayout)
{
    if (newLayout == nullptr)
        return;
    std::atomic_store (&layout, std::move (newLayout));
    layoutGeneration.fetch_add (1, std::memory_order_acq_rel);
    resetGestureState();
}

void MidiPedalController::startLearning (std::function<void (const PedalRawMessage&)> onMessage,
                                         std::function<void()> onDeviceLost)
{
    learnMessageCallback = std::move (onMessage);
    learnDeviceLostCallback = std::move (onDeviceLost);
    layoutGeneration.fetch_add (1, std::memory_order_acq_rel);   // drop queued normal events
    resetGestureState();
    learning.store (true, std::memory_order_release);
}

void MidiPedalController::stopLearning()
{
    learning.store (false, std::memory_order_release);
    learnMessageCallback = nullptr;
    learnDeviceLostCallback = nullptr;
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

    bool deviceVanished = false;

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
            resetGestureState();   // no release will arrive from a dead device
            deviceVanished = true;
            it = enabledDeviceIdentifiers.erase (it);
        }
        else
            ++it;
    }

    if (deviceVanished && learning.load (std::memory_order_acquire) && learnDeviceLostCallback)
    {
        auto notify = learnDeviceLostCallback;   // the callback may stop learning
        notify();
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
    auto raw = parsePedalMidiMessage (message);
    if (! raw.has_value())
        return;

    // Timestamp NOW, at MIDI arrival, not after the callAsync hop: gesture
    // timing (double-tap window, hold) must not include message-thread latency.
    // Same clock as timerCallback()'s poll time.
    const auto arrivalMs = static_cast<int64_t> (juce::Time::getMillisecondCounterHiRes());
    raw->timeMs = arrivalMs;

    juce::WeakReference<MidiPedalController> safeThis (this);

    if (learning.load (std::memory_order_acquire))
    {
        // Learn mode: never reaches the gesture path, so it cannot trigger actions.
        const auto rawCopy = *raw;
        juce::MessageManager::callAsync ([safeThis, rawCopy]()
        {
            if (auto* self = safeThis.get())
                if (self->learning.load (std::memory_order_acquire) && self->learnMessageCallback)
                {
                    auto callback = self->learnMessageCallback;   // copy: it may call stopLearning()
                    callback (rawCopy);
                }
        });
        return;
    }

    // Read the generation BEFORE the layout: setLayout() stores the layout and then bumps
    // the generation, so a racing swap can only make this event look older (dropped),
    // never stamp an old-layout match with the new generation.
    const auto generation = layoutGeneration.load (std::memory_order_acquire);
    const auto current = getLayout();
    const auto event = current->match (*raw);
    if (! event.has_value())
        return;

    const int buttonIndex = event->buttonIndex;
    const bool isDown = event->isDown;
    const bool oneShot = event->oneShot;

    if (! oneShot)
        physicallyDown[(size_t) buttonIndex].store (isDown, std::memory_order_release);

    juce::MessageManager::callAsync ([safeThis, buttonIndex, isDown, oneShot, generation, arrivalMs]()
    {
        if (auto* self = safeThis.get())
            self->handleButtonEvent (buttonIndex, isDown, oneShot, generation, arrivalMs);
    });
}

void MidiPedalController::handleButtonEvent (int buttonIndex, bool isDown, bool oneShot,
                                             uint32_t generation, int64_t arrivalMs)
{
    // Queued under an older layout (or before learn mode started): stale.
    if (generation != layoutGeneration.load (std::memory_order_acquire)
        || learning.load (std::memory_order_acquire)
        || buttonIndex < 0 || buttonIndex >= getLayout()->numButtons())
        return;

    auto& recognizer = *recognizers[(size_t) buttonIndex];
    if (isDown)
        recognizer.onPress (arrivalMs);
    else
        recognizer.onRelease (arrivalMs);

    if (oneShot)
        recognizer.onRelease (arrivalMs);   // single-message buttons have no release event
}

void MidiPedalController::timerCallback()
{
    const auto nowMs = static_cast<int64_t> (juce::Time::getMillisecondCounterHiRes());
    for (size_t i = 0; i < recognizers.size(); ++i)
        recognizers[i]->poll (nowMs, physicallyDown[i].load (std::memory_order_acquire));
}
