#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_data_structures/juce_data_structures.h>
#include "AudioState.h"
#include "LoopEngine.h"

//==============================================================================
/**
    AudioEngine - Core audio I/O engine for Miggy Loops.

    Owns the AudioDeviceManager and handles:
      - Separate input/output device selection
      - Lock-free real-time passthrough callback
      - Atomic level metering via AudioState
      - Device state persistence across launches (via PropertiesFile)
      - Graceful device disconnect/reconnect handling

    Thread safety:
      - audioDeviceIOCallbackWithContext() runs on the real-time audio thread.
        It performs ZERO allocations and ZERO locks.
      - All other methods run on the JUCE message thread.
*/
class AudioEngine final : public juce::AudioIODeviceCallback,
                          public juce::ChangeListener
{
public:
    //==========================================================================
    AudioEngine();
    ~AudioEngine() override;

    //==========================================================================
    /**
        Initialise the device manager, restore saved device settings, and
        register this object as the audio callback and change listener.
        Call once from the message thread before the UI is visible.
    */
    void initialise();

    /**
        Shutdown: remove audio callback, remove change listener, and persist
        current device settings to disk.
        Call from the message thread before destruction.
    */
    void shutdown();

    /**
        Expose the AudioDeviceManager so the UI can embed JUCE device selectors.
    */
    juce::AudioDeviceManager& getDeviceManager() { return deviceManager; }

    /**
        Expose the atomic state struct for UI polling (e.g. from a Timer).
        The UI reads values; the audio callback writes them.
    */
    AudioState& getAudioState() { return audioState; }

    /**
        Expose the LoopEngine for UI control (state transitions, UI queries).
        All LoopEngine state transition methods are message-thread only.
    */
    LoopEngine& getLoopEngine() { return loopEngine; }

    //==========================================================================
    // juce::AudioIODeviceCallback -- real-time thread, lock-free, zero-alloc

    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                          int numInputChannels,
                                          float* const* outputChannelData,
                                          int numOutputChannels,
                                          int numSamples,
                                          const juce::AudioIODeviceCallbackContext& context) override;

    void audioDeviceAboutToStart (juce::AudioIODevice* device) override;

    void audioDeviceStopped() override;

    void audioDeviceError (const juce::String& errorMessage) override;

    //==========================================================================
    // juce::ChangeListener -- message thread

    void changeListenerCallback (juce::ChangeBroadcaster* source) override;

private:
    //==========================================================================
    void saveDeviceState();

    //==========================================================================
    juce::AudioDeviceManager deviceManager;
    AudioState audioState;

    // LoopEngine must be declared after audioState (it takes AudioState& in its constructor)
    LoopEngine loopEngine { audioState };

    // Application properties for device state persistence
    juce::ApplicationProperties appProperties;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};
