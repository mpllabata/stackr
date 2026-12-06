#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginScan.h"

#include <atomic>
#include <functional>
#include <vector>

//==============================================================================
/**
    InputPluginChain -- hosts a small ordered chain of third-party AU/VST3 plugins
    at the head of the signal path (before any LoopEngine). See
    docs/design/tone-chain.md for the full design rationale.

    Thread safety:
      - processBlock() runs on the real-time audio thread. It performs ZERO
        allocations of its own. Hosted plugin code also runs here -- this is a
        deliberate, accepted exception to the app's normal RT guarantee (see
        docs/design/tone-chain.md §5); Miggy Loops does not control what a
        third-party plugin does inside its own processBlock.
      - Every other method (scanning, addPlugin/removePlugin, loadPreset) is
        message-thread only. Chain topology is never touched from the audio
        thread. JUCE 8's AudioProcessorGraph builds a new render sequence on the
        calling (message) thread and hands it to the audio thread through a
        lock-free exchange; the old sequence keeps ref-counted Node::Ptr's to
        its processors, so removing a node can never free a processor the audio
        thread is still running. While the graph's settings and the requested
        sequence disagree it outputs silence rather than racing. We additionally
        batch edits (UpdateKind::none + one rebuild()) so the audio thread never
        sees a half-wired intermediate topology.
      - Preset switches are made inaudible via a short mute-swap-unmute: the
        audio thread linearly ramps towards an atomic target gain (single writer
        on the message thread, single reader on the audio thread) and publishes
        the gain it reached; the message thread waits (bounded, never forever,
        and not at all if audio isn't running) for the mute to land.
      - Plugin instantiation: AUv3 plugins must be created asynchronously (or off
        the message thread). Use loadPresetAsync()/restoreStateAsync() for
        persisted state; the synchronous addPlugin()/loadPreset() are fine for
        VST3/AUv2 and tests.

    Scanning is OUT-OF-PROCESS (PluginScan.h): the app relaunches itself with
    --scan-plugin so a plugin that crashes while being probed cannot take the looper down.
    Loading a chosen plugin stays in-process (latency).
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
        Real-time audio thread. `inputMono` may be nullptr (no input device ->
        silence in). `outputStereo` must point at 2 channel pointers (a null
        channel is skipped), each `numSamples` long. Writes the processed (wet)
        signal -- does not add to existing content. numSamples larger than the
        prepared block size is processed in chunks; before prepare() it writes
        silence. With zero plugins the chain is a pass-through (mono -> L = R).
    */
    void processBlock (const float* inputMono, float* const* outputStereo, int numSamples) noexcept;

    /** Clears the plugins' internal state (delay lines, reverb tails, filters). Audio thread, between blocks: the engine
        calls it right before the chain starts running again after being bypassed, so stale audio from before the bypass
        is not played back into the fade-in (PLG-M1 (a)). */
    void resetPlugins() noexcept { graph.reset(); }

    //==========================================================================
    // Plugin discovery -- message thread only. Probing happens in a CHILD PROCESS (PluginScan.h);
    // a plugin that crashes/hangs/fails the probe is blacklisted and never offered or loaded.
    // Both calls are asynchronous: callbacks run on the message thread.

    /** Scans the default locations of every format in the background and adds the plugins that
        probed cleanly to the known list. retryBlacklisted clears the blacklist first. */
    void scanForPluginsAsync (bool retryBlacklisted = false,
                              std::function<void (const juce::String& currentPlugin)> progress = {},
                              std::function<void (int added, int blacklisted)> done = {});

    /** Probes one plugin file out-of-process (e.g. a known install path). `done` gets the plugin
        types it exposes (empty + error text on failure/blacklisted). */
    void scanFileAsync (const juce::File& file,
                        std::function<void (std::shared_ptr<juce::OwnedArray<juce::PluginDescription>>,
                                            const juce::String& error)> done);

    pluginscan::Blacklist& getBlacklist() noexcept { return blacklist; }
    pluginscan::Scanner&   getScanner() noexcept   { return scanner; }
    const juce::KnownPluginList& getKnownPlugins() const noexcept { return knownPluginList; }
    /** Persist / restore the scanned list so a relaunch doesn't re-probe every plugin (message thread). */
    std::unique_ptr<juce::XmlElement> knownPluginsToXml() const { return knownPluginList.createXml(); }
    void restoreKnownPlugins (const juce::XmlElement& xml) { knownPluginList.recreateFromXml (xml); }

    //==========================================================================
    // Chain editing -- message thread only. Never call from processBlock.

    using NodeID = juce::AudioProcessorGraph::NodeID;

    /** Appends a plugin to the end of the chain. Returns an invalid NodeID (id 0) on failure
        (e.g. the plugin failed to instantiate) -- callers must check before using the result. */
    NodeID addPlugin (const juce::PluginDescription& description);
    void   removePlugin (NodeID nodeId);

    /** Appends a plugin using createPluginInstanceAsync (required for AUv3; never blocks the message
        thread). `done` runs on the message thread: valid NodeID on success, else invalid + error text.
        Not called if the chain is destroyed first. */
    void addPluginAsync (const juce::PluginDescription& description,
                         std::function<void (NodeID, const juce::String& error)> done);

    /** Latency the chain adds, in samples: the plugins' CURRENT reported latencies summed (the chain is serial). Read from
        the plugins rather than the graph, which only refreshes its figure on a topology change, so a plugin that changes
        its latency later (oversampling switch, model change) is seen. Message thread. */
    int getLatencySamples() const noexcept;

    /** 1-based reorder within the visible chain (excludes the fixed I/O nodes). */
    void moveUp (NodeID nodeId);
    void moveDown (NodeID nodeId);

    /** Current chain order, audio-in to audio-out. */
    std::vector<NodeID> getChainOrder() const { return orderedPluginNodes; }
    juce::AudioProcessor* getProcessorForNode (NodeID nodeId) const;

    //==========================================================================
    // Presets -- see docs/design/tone-chain.md §4. Whole-state capture, not a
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

    /**
        Same as loadPreset() but instantiates plugins with createPluginInstanceAsync
        (required for AUv3), one slot at a time, without blocking the message thread
        between slots. `done` (optional) is called on the message thread with the
        number of slots loaded/skipped. A newer load request supersedes an in-flight
        one (the older one's `done` is not called).
    */
    void loadPresetAsync (const Preset& preset, std::function<void (int loaded, int skipped)> done = {});

    //==========================================================================
    // Tone switching (M5). Message thread only.

    struct SwitchResult
    {
        bool ok = false;        ///< false only if nothing could be applied
        bool inPlace = false;   ///< true = same plugins, state swapped under a mute (fast path)
        int loaded = 0, skipped = 0;
        double silentMs = 0.0;  ///< wall time from mute start to unmute complete (+ the unmute ramp)
        bool superseded = false;///< a newer load/switch replaced this one (or the chain went away); nothing to trust
        bool restored = false;  ///< the load failed part-way and the previous chain was reloaded
        juce::String error;
    };

    /** True when `preset` has exactly the plugins now loaded (same order), so only state needs swapping. */
    bool canApplyInPlace (const Preset& preset) const;

    /**
        Switches the chain to `preset`. Fast path (canApplyInPlace): mute ramp -> wait until the audio
        thread has stopped running the graph -> setStateInformation on each plugin -> unmute ramp. The
        audio thread is never blocked and never runs a plugin during its state change. Otherwise falls
        back to loadPresetAsync (re-instantiates; slow). `done` always runs on the message thread
        (synchronously on the fast path).
    */
    void switchToPreset (const Preset& preset, std::function<void (const SwitchResult&)> done = {},
                         std::function<void()> beforeUnmute = {});

    /** Called (message thread) right before any plugin node is removed/destroyed, so the owner can close
        plugin editors that would otherwise outlive their processor. */
    std::function<void()> onBeforeTeardown;

    /** Crash-guard hooks (message thread): begin(name) before a plugin is created / has its state restored, end()
        once that is done (success, failure or abandoned). Lets the owner arm a "was loading" marker around every
        load path, including tone switches. */
    std::function<void (const juce::String& pluginName)> onPluginLoadBegin;
    std::function<void()> onPluginLoadEnd;

    //==========================================================================
    // Persistence -- serialise the whole chain (plugin descriptions + state blobs)
    // so the app can remember the sound across launches. All message-thread only.

    static juce::ValueTree presetToValueTree (const Preset& preset);
    /** Tolerant: wrong/invalid tree -> empty preset; slots with unparsable descriptions are dropped. */
    static Preset presetFromValueTree (const juce::ValueTree& tree);

    static juce::MemoryBlock presetToMemoryBlock (const Preset& preset);
    static Preset presetFromMemoryBlock (const void* data, size_t size);

    juce::MemoryBlock saveState (const juce::String& name = "Current") const;
    /** Missing/uninstalled plugins are skipped; corrupt data yields an empty chain, never a crash. */
    void restoreState (const void* data, size_t size);
    void restoreStateAsync (const void* data, size_t size,
                            std::function<void (int loaded, int skipped)> done = {});

    /** Main buses only (PLG-M2: sidechain/aux buses are never fed, so they are disabled) and a layout negotiated for
        the plugin (PLG-H3): stereo/stereo, then mono/mono, mono/stereo, stereo/mono; else the plugin's own default.
        Message thread, before the plugin is prepared. Public so tests can check what a plugin ends up with. */
    static void configureBuses (juce::AudioProcessor& processor);

    /** Name of the first plugin in `preset` that cannot be loaded now (blacklisted or no longer installed); "" if all can. */
    juce::String firstUnavailablePlugin (const Preset& preset) const;

    //==========================================================================
    // Test hooks (message thread). Insert an in-process processor at the end of the chain.
    NodeID addProcessorForTesting (std::unique_ptr<juce::AudioProcessor> processor);
    /** Adopts a ready-made plugin instance (with the slot's state applied) -- lets tests fake a real plugin. */
    NodeID addInstanceForTesting (std::unique_ptr<juce::AudioPluginInstance> instance, const PluginSlotState& slot = {})
    {
        auto id = adoptInstance (std::move (instance), slot);
        connectChainInOrder();
        return id;
    }
    /** Gain the audio thread has actually reached (published each chunk). */
    float getPublishedGain() const noexcept { return publishedGain.load (std::memory_order_relaxed); }
    void  setTargetGainForTesting (float g) noexcept { targetGain.store (g, std::memory_order_relaxed); }

private:
    //==========================================================================
    void connectChainInOrder();       // message thread only
    void removeAllPluginNodes();      // message thread only
    /** Sets the target and waits (bounded) until the audio thread reports having reached it.
        Returns false on timeout or if the audio thread isn't running (never blocks forever). */
    bool rampAndWait (float target, int timeoutMs);
    /** After a mute landed: waits (bounded) until the audio thread reports it is no longer running the graph. */
    bool waitForGraphIdle (int timeoutMs);
    int  idleGraceMs() const noexcept;
    struct LoadCallbacks;
    void loadPresetAsyncImpl (const Preset& preset, LoadCallbacks callbacks);
    void processChunk (const float* inputMono, float* outL, float* outR, int n) noexcept;
    NodeID adoptInstance (std::unique_ptr<juce::AudioPluginInstance> instance, const PluginSlotState& slot);
    struct AsyncLoad;
    void startAsyncSlot (std::shared_ptr<AsyncLoad> load);

    //==========================================================================
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPluginList;
    pluginscan::Blacklist blacklist;
    pluginscan::Scanner scanner { knownPluginList, blacklist }; // joined in its dtor; declared after the above

    juce::AudioProcessorGraph graph;
    NodeID audioInNodeId, audioOutNodeId;

    std::vector<NodeID> orderedPluginNodes; // message-thread only, audio-in to audio-out order

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;

    // RT-safe mute ramp. Audio thread owns `currentGain` and moves it linearly towards
    // `targetGain` (message thread is the only writer) and publishes it in `publishedGain`.
    std::atomic<float> targetGain { 1.0f };
    std::atomic<float> publishedGain { 1.0f };
    std::atomic<unsigned> blocksProcessed { 0 };
    std::atomic<bool> prepared { false };
    // Idle handshake (tone switching), so the message thread can change plugin state without racing the
    // plugin's processBlock. The audio thread numbers each chunk (chunksStarted, bumped before it reads
    // targetGain) and records the last chunk that skipped the graph (lastIdleChunk). A chunk that started
    // after the message thread muted and still skipped the graph proves the graph has stopped for good.
    // seq_cst on graphBusy / chunksStarted / targetGain makes "mute, then check" race-free (store-load).
    std::atomic<unsigned> chunksStarted { 0 };
    std::atomic<unsigned> lastIdleChunk { 0 };
    std::atomic<bool> graphBusy { false }; // audio thread is inside a chunk, up to the end of the graph call
    // Set by the message thread when audio has not run for the grace period (stalled elsewhere, or stopped):
    // the next chunk must skip the graph even though its gain never ramped down (it hard-mutes instead).
    std::atomic<bool> forceIdle { false };
    float currentGain = 1.0f;
    float rampStepPerSample = 0.01f; // set in prepare()
    std::atomic<unsigned> loadGeneration { 0 };
    // True from loadPresetAsync() until the chain is fully wired. prepare() keeps the output muted
    // while this is set so a device (re)start mid-load never unmutes a half-built chain.
    std::atomic<bool> loadInFlight { false };

    // Pre-allocated scratch buffer for the graph's own processing (RT: no alloc in processBlock).
    juce::AudioBuffer<float> scratchBuffer;
    float* scratchPtrs[2] = { nullptr, nullptr };
    juce::MidiBuffer scratchMidi; // always empty; the graph API requires a MidiBuffer argument

    JUCE_DECLARE_WEAK_REFERENCEABLE (InputPluginChain)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InputPluginChain)
};
