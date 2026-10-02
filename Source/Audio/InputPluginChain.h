#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <atomic>
#include <vector>

//==============================================================================
/**
    InputPluginChain -- hosts a small ordered chain of third-party AU/VST3 plugins
    at the head of the signal path (before any LoopEngine). See
    .planning/TONE-CHAIN-ARCHITECTURE.md for the full design rationale.

    Thread safety:
      - processBlock() runs on the real-time audio thread. It performs ZERO
        allocations of its own. Hosted plugin code also runs here -- this is a
        deliberate, accepted exception to the app's normal RT guarantee (see
        TONE-CHAIN-ARCHITECTURE.md §5); Miggy Loops does not control what a
        third-party plugin does inside its own processBlock.
      - Every other method (scanning, addPlugin/removePlugin, loadPreset) is
        message-thread only. Chain topology is never touched from the audio
        thread. juce::AudioProcessorGraph::rebuild() is synchronous when called
        from the thread that owns it (the message thread here), so a preset
        load's topology swap completes before this call returns.
      - Preset switches are made inaudible via a short mute-swap-unmute: the
        audio thread continuously smooths towards an atomic target gain
        (relaxed load, single writer/single reader per direction), so the
        message thread only ever needs to flip the target and wait out the
        ramp -- no additional lock is introduced.

    Known simplification (first pass, see .planning/phases/08-tone-chain/08-01-PLAN.md):
    scanning is currently IN-PROCESS (juce::PluginDirectoryScanner). The design
    calls for out-of-process scanning so a plugin that crashes while being
    probed doesn't take the whole app down during discovery -- that hardening
    is not yet implemented and should land before this ships to a real user.
*/
class InputPluginChain
{
public:
    //==========================================================================
    InputPluginChain();
    ~InputPluginChain();

    //==========================================================================
    // Message thread only.
    void prepare (double sampleRate, int blockSize);

    /**
        Real-time audio thread. `inputMono` may be nullptr (no input device).
        `outputStereo` must have 2 valid channel pointers, each `numSamples` long.
        Writes the processed (wet) signal -- does not add to existing content.
    */
    void processBlock (const float* inputMono, float* const* outputStereo, int numSamples) noexcept;

    //==========================================================================
    // Plugin discovery -- message thread only. See class doc: in-process for now.
    void scanForPlugins();
    const juce::KnownPluginList& getKnownPlugins() const noexcept { return knownPluginList; }

    //==========================================================================
    // Chain editing -- message thread only. Never call from processBlock.

    using NodeID = juce::AudioProcessorGraph::NodeID;

    /** Appends a plugin to the end of the chain. Returns an invalid NodeID (id 0) on failure
        (e.g. the plugin failed to instantiate) -- callers must check before using the result. */
    NodeID addPlugin (const juce::PluginDescription& description);
    void   removePlugin (NodeID nodeId);

    /** 1-based reorder within the visible chain (excludes the fixed I/O nodes). */
    void moveUp (NodeID nodeId);
    void moveDown (NodeID nodeId);

    /** Current chain order, audio-in to audio-out. */
    std::vector<NodeID> getChainOrder() const { return orderedPluginNodes; }
    juce::AudioProcessor* getProcessorForNode (NodeID nodeId) const;

    //==========================================================================
    // Presets -- see TONE-CHAIN-ARCHITECTURE.md §4. Whole-state capture, not a
    // program/preset-list reference: no tested plugin exposes one to the host.

    struct PluginSlotState
    {
        juce::PluginDescription description;
        juce::MemoryBlock state;
    };

    struct Preset
    {
        juce::String name;
        std::vector<PluginSlotState> slots; // audio-in to audio-out order
    };

    Preset savePreset (const juce::String& name) const;

    /**
        Message-thread only. Rebuilds the chain to match `preset`, performing a
        mute-swap-unmute around the topology change (~10-15ms fade each way) so
        the switch is inaudible. A slot whose plugin can't be instantiated
        (e.g. uninstalled since the preset was saved) is skipped, logged, and
        does not abort the rest of the load.
    */
    void loadPreset (const Preset& preset);

private:
    //==========================================================================
    void connectChainInOrder();       // message thread only
    void removeAllPluginNodes();      // message thread only
    void rampTo (float target, int waitMs);

    //==========================================================================
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPluginList;

    juce::AudioProcessorGraph graph;
    NodeID audioInNodeId, audioOutNodeId;

    std::vector<NodeID> orderedPluginNodes; // message-thread only, audio-in to audio-out order

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;

    // RT-safe mute ramp. Audio thread owns `currentGain` and smooths it towards
    // `targetGain` every block; the message thread only ever writes `targetGain`.
    std::atomic<float> targetGain { 1.0f };
    float currentGain = 1.0f;

    // Pre-allocated scratch buffer for the graph's own processing (RT: no alloc in processBlock).
    juce::AudioBuffer<float> scratchBuffer;
    juce::MidiBuffer scratchMidi; // always empty; the graph API requires a MidiBuffer argument

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InputPluginChain)
};
