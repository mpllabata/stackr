#include "AudioEngine.h"

//==============================================================================
AudioEngine::AudioEngine()
{
    // Configure application properties for device state persistence.
    // Settings file: ~/Library/Application Support/MiggyLoops/MiggyLoops.settings
    juce::PropertiesFile::Options options;
    options.applicationName  = "MiggyLoops";
    options.folderName       = "MiggyLoops";
    options.filenameSuffix   = ".settings";
    options.osxLibrarySubFolder = "Application Support";
    appProperties.setStorageParameters (options);
}

AudioEngine::~AudioEngine()
{
    // Ensure shutdown is called before destruction.
    // If the owner forgot, do a best-effort cleanup to avoid dangling callbacks.
    deviceManager.removeAudioCallback (this);
    deviceManager.removeChangeListener (this);
}

//==============================================================================
void AudioEngine::initialise()
{
    // Attempt to restore previously saved device state
    std::unique_ptr<juce::XmlElement> savedXml;

    if (auto* settings = appProperties.getUserSettings())
    {
        savedXml = settings->getXmlValue ("audioDeviceState");
    }

    // initialise(numInputChannels, numOutputChannels, savedState, selectDefaultDeviceOnFailure)
    // 1 input channel (guitar mono), 2 output channels (stereo monitoring)
    juce::String initError = deviceManager.initialise (1, 2, savedXml.get(), true);

    if (initError.isNotEmpty())
    {
        // Non-fatal: device may not be connected. Continue with no device.
        // Error will be reflected via deviceConnected == false.
    }

    // Determine initial connection state
    auto* currentDevice = deviceManager.getCurrentAudioDevice();

    if (currentDevice == nullptr)
    {
        audioState.deviceConnected.store (false, std::memory_order_relaxed);
    }
    else
    {
        // If we ended up on Built-in, treat as "not an audio interface" --
        // the user needs to connect their interface to start recording.
        const juce::String deviceName = currentDevice->getName();
        if (deviceName.containsIgnoreCase ("Built-in") ||
            deviceName.containsIgnoreCase ("Built In"))
        {
            audioState.deviceConnected.store (false, std::memory_order_relaxed);
        }
        else
        {
            audioState.deviceConnected.store (true, std::memory_order_relaxed);
        }
    }

    // Register as the audio I/O callback
    deviceManager.addAudioCallback (this);

    // Register to be notified of device list and selection changes
    deviceManager.addChangeListener (this);
}

//==============================================================================
void AudioEngine::shutdown()
{
    deviceManager.removeAudioCallback (this);
    deviceManager.removeChangeListener (this);

    saveDeviceState();
}

//==============================================================================
// Real-time thread -- ZERO allocations, ZERO locks, ZERO system calls
void AudioEngine::audioDeviceIOCallbackWithContext (
    const float* const* inputChannelData,
    int                 numInputChannels,
    float* const*       outputChannelData,
    int                 numOutputChannels,
    int                 numSamples,
    const juce::AudioIODeviceCallbackContext& /*context*/)
{
    // Disable denormal floating-point numbers to prevent CPU spikes.
    // This MUST be the first line.
    juce::ScopedNoDenormals noDenormals;

    // Read gain values (written by UI thread) -- relaxed: no ordering needed
    const float inputGainValue  = audioState.inputGain.load  (std::memory_order_relaxed);
    const float monitorGainValue = audioState.monitorGain.load (std::memory_order_relaxed);
    const float totalGain = inputGainValue * monitorGainValue;

    // Get input pointer (mono input channel 0)
    const float* input = (numInputChannels > 0) ? inputChannelData[0] : nullptr;

    if (input != nullptr)
    {
        // Track peak level for UI metering
        float peak = 0.0f;
        for (int i = 0; i < numSamples; ++i)
            peak = std::max (peak, std::abs (input[i] * inputGainValue));

        audioState.inputPeakLevel.store (peak, std::memory_order_relaxed);

        // Passthrough: copy input to all output channels with combined gain
        for (int ch = 0; ch < numOutputChannels; ++ch)
        {
            if (outputChannelData[ch] != nullptr)
            {
                juce::FloatVectorOperations::copyWithMultiply (
                    outputChannelData[ch], input, totalGain, numSamples);
            }
        }
    }
    else
    {
        // No input: silence all outputs
        audioState.inputPeakLevel.store (0.0f, std::memory_order_relaxed);

        for (int ch = 0; ch < numOutputChannels; ++ch)
        {
            if (outputChannelData[ch] != nullptr)
            {
                juce::FloatVectorOperations::clear (outputChannelData[ch], numSamples);
            }
        }
    }
}

//==============================================================================
// Called on the audio thread just before streaming begins
void AudioEngine::audioDeviceAboutToStart (juce::AudioIODevice* device)
{
    if (device == nullptr)
        return;

    const double sampleRate  = device->getCurrentSampleRate();
    const int    bufferSize  = device->getCurrentBufferSizeSamples();
    const int    inLatency   = device->getInputLatencyInSamples();
    const int    outLatency  = device->getOutputLatencyInSamples();

    audioState.currentSampleRate.store  (sampleRate,  std::memory_order_relaxed);
    audioState.currentBufferSize.store  (bufferSize,  std::memory_order_relaxed);

    // Round-trip latency: input latency + one buffer + output latency, in ms
    const double rttMs = ((inLatency + bufferSize + outLatency) / sampleRate) * 1000.0;
    audioState.roundTripLatencyMs.store (rttMs, std::memory_order_relaxed);

    audioState.deviceConnected.store (true, std::memory_order_relaxed);
}

//==============================================================================
void AudioEngine::audioDeviceStopped()
{
    audioState.deviceConnected.store (false, std::memory_order_relaxed);
}

//==============================================================================
// Can be called from any thread -- only set the atomic flag, nothing else
void AudioEngine::audioDeviceError (const juce::String& /*errorMessage*/)
{
    // Store-only: no allocation, no logging, no locks
    audioState.glitchDetected.store (true, std::memory_order_relaxed);
}

//==============================================================================
// Called on the message thread when the device list or selection changes
void AudioEngine::changeListenerCallback (juce::ChangeBroadcaster* /*source*/)
{
    auto* currentDevice = deviceManager.getCurrentAudioDevice();

    if (currentDevice == nullptr)
    {
        audioState.deviceConnected.store (false, std::memory_order_relaxed);
        return;
    }

    // Update latency info now that the device may have changed
    const double sampleRate  = currentDevice->getCurrentSampleRate();
    const int    bufferSize  = currentDevice->getCurrentBufferSizeSamples();
    const int    inLatency   = currentDevice->getInputLatencyInSamples();
    const int    outLatency  = currentDevice->getOutputLatencyInSamples();

    if (sampleRate > 0.0)
    {
        audioState.currentSampleRate.store  (sampleRate, std::memory_order_relaxed);
        audioState.currentBufferSize.store  (bufferSize, std::memory_order_relaxed);

        const double rttMs = ((inLatency + bufferSize + outLatency) / sampleRate) * 1000.0;
        audioState.roundTripLatencyMs.store (rttMs, std::memory_order_relaxed);
    }

    audioState.deviceConnected.store (true, std::memory_order_relaxed);
}

//==============================================================================
void AudioEngine::saveDeviceState()
{
    if (auto* settings = appProperties.getUserSettings())
    {
        if (auto xml = deviceManager.createStateXml())
        {
            settings->setValue ("audioDeviceState", xml.get());
            settings->saveIfNeeded();
        }
    }
}
