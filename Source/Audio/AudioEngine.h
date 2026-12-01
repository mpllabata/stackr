#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_data_structures/juce_data_structures.h>
#include "AudioState.h"
#include "TrackState.h"
#include "LoopEngine.h"
#include "InputPluginChain.h"
#include "ToneChainPlugins.h"
#include "Groups.h"
#include "TempoControl.h"
#include "Metronome.h"
#include "../Drums/DrumEngine.h"

#include <atomic>

//==============================================================================
/**
    AudioEngine - Core audio I/O engine for Miggy Loops.

    Owns the AudioDeviceManager and handles:
      - Separate input/output device selection
      - Lock-free real-time passthrough callback with 4-track mixing
      - Atomic level metering via AudioState
      - Per-track volume/mute/solo via TrackState array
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
    static constexpr int NUM_TRACKS = 4;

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
    /** APP-H2: the last device open/restore error (initialise / hot-plug reopen), returned once then cleared. Message thread. */
    /** True when the settings file existed before this launch touched it (an install that predates a given setting). */
    bool wasExistingInstall() const noexcept { return existingInstall; }
    juce::String takeDeviceError() { auto e = deviceError; deviceError.clear(); return e; }
    juce::PropertiesFile* getUserSettings() { return appProperties.getUserSettings(); }

    /**
        Expose the atomic state struct for UI polling (e.g. from a Timer).
        The UI reads values; the audio callback writes them.
    */
    AudioState& getAudioState() { return audioState; }

    /**
        Expose per-track TrackState for UI polling and control.
    */
    TrackState& getTrackState (int i) { return trackStates[i]; }

    /**
        Expose a LoopEngine for UI control (state transitions, UI queries).
        All LoopEngine state transition methods are message-thread only.
    */
    LoopEngine& getLoopEngine (int i) { return *loopEngines[i]; }

    /**
        RC sync (see RcSync.h): publish the master loop length and which track defined it
        (0 / any = no master). Message thread. The audio thread owns the master clock and
        syncs it to that track's playhead when the length changes.
    */
    void setMasterLength (int64_t lengthSamples, int masterTrackIndex)
    {
        masterTrack.store (masterTrackIndex, std::memory_order_relaxed);
        masterLength.store (lengthSamples, std::memory_order_release);
    }

    int64_t getMasterLengthPublished() const noexcept { return masterLength.load (std::memory_order_relaxed); }   ///< tests / diagnostics

    /** Samples until the next master-loop boundary as of the last audio block; -1 when there is no
        running master timeline. Message thread (relaxed read; stale by up to one block). */
    int64_t getMasterSamplesToBoundary() const noexcept
    {
        return masterSamplesToBoundary.load (std::memory_order_relaxed);
    }

    /** Track groups (see Groups.h, M12; replaces the M4 sections): config publication + queued change.
        Message thread writes, the audio thread executes changes sample-accurately at loop end / bar / now.
        (Was getSections() returning sections::SectionControl.) */
    groups::GroupControl& getGroups() { return groupControl; }

    /** Tempo grid / metronome / count-in control atomics (see TempoControl.h, M8). Message thread writes,
        audio thread reads; displayPos flows back. The click is added to the OUTPUT only. */
    TempoControl& getTempo() { return tempoControl; }

    /** Drum machine (M14): sampler + song/preview pattern players driven by the tempo grid. Output only (never
        recorded). Message thread publishes kits/grooves and sends commands via getDrums().control(). */
    drums::DrumEngine& getDrums() { return drumEngine; }

    /** Test hook: do what a device start does (buffers, click voices) without a device. */
    /** keepLoops=false (default) = a full reset like a first start, so test rigs can re-prepare at the same rate. */
    void prepareForTesting (double sampleRate, int bufferSize, bool keepLoops = false);

    /** Convenience: number of tracks. */
    static constexpr int getNumTracks() { return NUM_TRACKS; }

    //==========================================================================
    /**
        Tone Chain (see .planning/TONE-CHAIN-ARCHITECTURE.md). Off by default --
        Plan 08-01 lands the backend wired in but disabled until real-guitar
        verification (08-02) passes. Message-thread only.
    */
    InputPluginChain& getInputPluginChain() { return *inputPluginChain; }
    void setToneChainEnabled (bool enabled);   // also republishes the chain latency
    /** Message thread: re-reads the chain's reported latency and publishes it for the loop compensation (AUD-M7).
        Call after anything that can change it (plugin load/switch); cheap, so a periodic UI call is fine. */
    void refreshToneChainLatency();
    bool isToneChainEnabled() const { return toneChainEnabled.load (std::memory_order_relaxed); }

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
    bool hasAnyTrackContent() const;
    void flagSampleRateChangeIfNeeded (double newSampleRate);
    void handleLatencyMeasurement (const float* input,
                                   float* const* outputChannelData,
                                   int numOutputChannels,
                                   int numSamples);
    void saveDeviceState();
    bool currentDeviceIsBuiltIn() const;
    void updateDeviceConnectedFlag();
    bool isPreferredDeviceAvailable() const;
    void handleDeviceListChange();

    //==========================================================================
    juce::AudioDeviceManager deviceManager;
    AudioState audioState;

    // Per-track state and engine arrays (trackStates must be declared before loopEngines)
    TrackState trackStates[NUM_TRACKS];
    std::unique_ptr<LoopEngine> loopEngines[NUM_TRACKS];

    // RC sync master timeline. masterLength/masterTrack: message thread -> audio thread.
    // rtMasterLength/rtClock: audio thread only (clock = samples since the timeline started;
    // parked at 0 while no track is playing/overdubbing/recording).
    std::atomic<int64_t> masterLength { 0 };
    std::atomic<int>     masterTrack  { 0 };
    int64_t rtMasterLength = 0;
    int64_t rtClock = 0;
    std::atomic<int64_t> masterSamplesToBoundary { -1 }; // audio thread -> message thread (tone switch quantize)

    // Tempo grid / metronome / count-in (M8). rt* members are audio-thread-owned.
    TempoControl tempoControl;
    Metronome metronome;
    bool    rtCountInActive = false;   // count-in clicks running (until the held track is Recording)
    int64_t rtCountInRemaining = 0;    // samples until the NOMINAL downbeat; negative while the latency compensation elapses
    int64_t rtCountInComp = 0;         // round-trip compensation the track adds to its start (same as later loops)
    int64_t rtFirstLoopComp = 0;       // same, remembered while the first loop records (lattice = recorded + comp)
    int     rtCountInTrack = 0;
    int     rtSeenCountInSerial = 0;
    int     rtSeenIdleSerial = 0;
    std::array<int, NUM_TRACKS> rtInstantSeen {};   // last armSerial of an instant record start already handled
    bool    rtClockResync = false;     // masterLength changed: re-read the master playhead after the block
    int64_t rtIdleClock = 0;           // free-running click clock while nothing else defines the position
    void prepareAudio (double sampleRate, int bufferSize, int inLatency, int outLatency, bool allowKeepLoops);
    /** One callback block of at most the prepared size (AUD-H1: the public callback chunks oversize blocks).
        peakAccum: when non-null the chunk's input peak is max-ed into it instead of being published, so an
        oversize block publishes one peak over all its chunks. */
    void processChunk (const float* input, float* const* outputChannelData, int numOutputChannels, int numSamples,
                       float* peakAccum = nullptr);

    void renderClickTail (float* const* out, int numOutputChannels, int numSamples) noexcept;
    void renderClick (float* const* out, int numOutputChannels, int numSamples,
                      int64_t masterLen, bool timelineRan, int64_t clockAtStart) noexcept;

    drums::DrumEngine drumEngine;      // M14: audio-thread state lives inside it

    groups::GroupControl groupControl;
    groups::GroupRuntime groupRuntime;     // audio thread only
    void executeGroupEvent (const groups::Event& e, int64_t clockAt, bool timelineActive) noexcept;

    // Sizing reference for the prepared block (device blocks larger than this are chunked). Muted tracks no longer use it (AUD-L1).
    juce::AudioBuffer<float> scratchOutput;
    float* scratchPtrs[2] = { nullptr, nullptr };
    std::atomic<double> lastPreparedSampleRate { 0.0 };

    // Tone Chain: pre-allocated buffers so processing it introduces no RT allocation.
    std::unique_ptr<InputPluginChain> inputPluginChain;
    std::atomic<bool> toneChainEnabled { false };
    juce::AudioBuffer<float> toneChainOutput; // 2ch, chain's wet stereo output
    float* toneChainOutputPtrs[2] = { nullptr, nullptr };
    tonechain::BypassCrossfade toneChainFade; // audio thread only: ramped bypass (PLG-M1)
    juce::AudioBuffer<float> toneChainMono;   // 1ch, L+R summed to feed the (mono) loop engines
    juce::AudioBuffer<float> toneChainDry;    // 1ch, raw input delayed by the chain latency (bypass fade, B5)
    tonechain::DryDelay toneChainDryDelay;    // audio thread only
    int  toneChainPrime = 0;                  // audio thread only: samples the restarted chain still runs silently (its latency) before fading in
    bool toneChainRanLastBlock = false;       // audio thread only: prime the plugins when the chain restarts after a bypass
    std::atomic<bool> toneChainIdle { true }; // audio -> message: chain not processed last block, safe to reset() it

    // RT-owned loopback measurement state. Cross-thread request/result lives in AudioState.
    bool latencyMeasureActive = false;
    int  latencyMeasurePulseSamplesRemaining = 0;
    int  latencyMeasureSamplesElapsed = 0;
    int  latencyMeasureIgnoreSamples = 0;
    int  latencyMeasureTimeoutSamples = 0;

    // Application properties for device state persistence
    juce::ApplicationProperties appProperties;

    // Message-thread only: hot-plug recovery of the saved interface.
    juce::String deviceError;
    bool existingInstall = false;
    void sanitiseChannelSetup();   // APP-H2: drop saved channel picks beyond the open device's channel count
    bool preferredWasAvailable = false;
    bool reopeningPreferred = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioEngine)
};
