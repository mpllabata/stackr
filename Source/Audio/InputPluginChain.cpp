#include "InputPluginChain.h"

#include <algorithm>
#include <iterator>

namespace
{
    // Mute-swap-unmute ramp time (docs/design/tone-chain.md §5): long enough to be
    // inaudible as a click, short enough that a preset switch doesn't feel laggy.
    constexpr double muteRampSeconds = 0.010;
    constexpr int    muteWaitTimeoutMs = 200;  // hard upper bound on the message-thread wait
    constexpr int    audioIdleGraceMs  = 40;   // no blocks processed this long => audio isn't running
}

//==============================================================================
InputPluginChain::InputPluginChain()
{
    juce::addDefaultFormatsToManager (formatManager);

    using IOProcessor = juce::AudioProcessorGraph::AudioGraphIOProcessor;
    audioInNodeId  = graph.addNode (std::make_unique<IOProcessor> (IOProcessor::audioInputNode))->nodeID;
    audioOutNodeId = graph.addNode (std::make_unique<IOProcessor> (IOProcessor::audioOutputNode))->nodeID;
}

InputPluginChain::~InputPluginChain()
{
    ++loadGeneration; // abandon any in-flight async load
    masterReference.clear();
}

//==============================================================================
void InputPluginChain::prepare (double sampleRate, int blockSize)
{
    // Message thread, with the audio stream stopped (called from audioDeviceAboutToStart).
    prepared.store (false, std::memory_order_release);

    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    currentBlockSize  = juce::jmax (1, blockSize);

    scratchBuffer.setSize (2, currentBlockSize, false, false, true);
    scratchPtrs[0] = scratchBuffer.getWritePointer (0);
    scratchPtrs[1] = scratchBuffer.getWritePointer (1);

    graph.setPlayConfigDetails (2, 2, currentSampleRate, currentBlockSize);
    graph.prepareToPlay (currentSampleRate, currentBlockSize); // re-prepares every hosted node

    rampStepPerSample = (float) (1.0 / juce::jmax (1.0, muteRampSeconds * currentSampleRate));

    // Start settled (no ramp on the first block). Normally un-muted; but if an async load is in
    // flight the chain is mid-rebuild, so stay muted -- the load's completion sets the target to 1
    // and the audio thread then ramps up instead of jumping.
    const float startGain = loadInFlight.load (std::memory_order_acquire) ? 0.0f : 1.0f;
    currentGain = startGain;
    targetGain.store (startGain, std::memory_order_relaxed);
    publishedGain.store (startGain, std::memory_order_relaxed);

    connectChainInOrder();
    prepared.store (true, std::memory_order_release);
}

//==============================================================================
void InputPluginChain::processBlock (const float* inputMono, float* const* outputStereo, int numSamples) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    if (numSamples <= 0 || outputStereo == nullptr)
        return;

    const int maxBlock = scratchBuffer.getNumSamples();

    if (! prepared.load (std::memory_order_acquire) || maxBlock <= 0)
    {
        for (int ch = 0; ch < 2; ++ch)
            if (outputStereo[ch] != nullptr)
                juce::FloatVectorOperations::clear (outputStereo[ch], numSamples);
        return;
    }

    // Never hand the graph more samples than it was prepared for.
    for (int done = 0; done < numSamples; done += maxBlock)
    {
        const int n = juce::jmin (maxBlock, numSamples - done);
        processChunk (inputMono != nullptr ? inputMono + done : nullptr,
                      outputStereo[0] != nullptr ? outputStereo[0] + done : nullptr,
                      outputStereo[1] != nullptr ? outputStereo[1] + done : nullptr,
                      n);
    }
}

void InputPluginChain::processChunk (const float* inputMono, float* outL, float* outR, int n) noexcept
{
    auto* l = scratchPtrs[0];
    auto* r = scratchPtrs[1];

    // Duplicate mono guitar input to both channels feeding the graph.
    if (inputMono != nullptr)
    {
        juce::FloatVectorOperations::copy (l, inputMono, n);
        juce::FloatVectorOperations::copy (r, inputMono, n);
    }
    else
    {
        juce::FloatVectorOperations::clear (l, n);
        juce::FloatVectorOperations::clear (r, n);
    }

    // Fully muted and staying muted: skip the graph entirely. The message thread relies on this to
    // change plugin state without racing a plugin's processBlock (tone switching): mark the chunk busy
    // and number it *before* reading targetGain (seq_cst), so a chunk the message thread counts as
    // "started after I muted" is guaranteed to see the mute. The target load also acquires plugin
    // state written while muted before the graph runs again.
    const unsigned chunk = chunksStarted.load (std::memory_order_relaxed) + 1; // audio thread is the only writer
    graphBusy.store (true, std::memory_order_seq_cst);
    chunksStarted.store (chunk, std::memory_order_seq_cst);
    const float target = targetGain.load (std::memory_order_seq_cst);
    if (forceIdle.load (std::memory_order_seq_cst))
        currentGain = 0.0f;   // the message thread stopped waiting for a ramp: hard mute (audio had stalled anyway)
    const bool idle = currentGain <= 0.0f && target <= 0.0f;

    if (idle)
    {
        juce::FloatVectorOperations::clear (l, n);
        juce::FloatVectorOperations::clear (r, n);
        lastIdleChunk.store (chunk, std::memory_order_release);
    }
    else
    {
        // Hosted third-party plugin code runs inside this call -- deliberate,
        // accepted exception to the app's normal RT guarantee (see class doc).
        // The view aliases our pre-allocated scratch memory (no allocation) and has
        // exactly n samples, so the graph never processes more than the host gave us.
        juce::AudioBuffer<float> view (scratchPtrs, 2, n);
        graph.processBlock (view, scratchMidi);
    }
    graphBusy.store (false, std::memory_order_release);

    // Mute-swap-unmute: linear ramp towards whatever the message thread last requested.

    if (currentGain != target)
    {
        float g = currentGain;
        const float step = rampStepPerSample;

        for (int i = 0; i < n; ++i)
        {
            if (g < target)      g = juce::jmin (target, g + step);
            else if (g > target) g = juce::jmax (target, g - step);

            l[i] *= g;
            r[i] *= g;
        }

        currentGain = g;
    }
    else if (target != 1.0f)
    {
        juce::FloatVectorOperations::multiply (l, target, n);
        juce::FloatVectorOperations::multiply (r, target, n);
    }

    publishedGain.store (currentGain, std::memory_order_relaxed);
    blocksProcessed.fetch_add (1, std::memory_order_relaxed);

    if (outL != nullptr) juce::FloatVectorOperations::copy (outL, l, n);
    if (outR != nullptr) juce::FloatVectorOperations::copy (outR, r, n);
}

//==============================================================================
void InputPluginChain::scanForPluginsAsync (bool retryBlacklisted,
                                            std::function<void (const juce::String&)> progress,
                                            std::function<void (int added, int blacklisted)> done)
{
    scanner.scanAllAsync (formatManager, retryBlacklisted, std::move (progress), std::move (done));
}

void InputPluginChain::scanFileAsync (const juce::File& file,
                                      std::function<void (std::shared_ptr<juce::OwnedArray<juce::PluginDescription>>,
                                                          const juce::String&)> done)
{
    scanner.scanFileAsync (formatManager, file, std::move (done));
}

//==============================================================================
void InputPluginChain::configureBuses (juce::AudioProcessor& p)
{
    using Set = juce::AudioChannelSet;

    const auto mainSetFor = [] (int channels) { return channels == 1 ? Set::mono() : Set::stereo(); };

    auto layoutFor = [&] (int inCh, int outCh)
    {
        auto layout = p.getBusesLayout();
        // Aux/sidechain buses: off. Nothing ever feeds them and a plugin that auto-detects a sidechain would gate on silence.
        for (int i = 1; i < layout.inputBuses.size(); ++i)  layout.inputBuses.getReference (i)  = Set::disabled();
        for (int i = 1; i < layout.outputBuses.size(); ++i) layout.outputBuses.getReference (i) = Set::disabled();
        if (layout.inputBuses.size() > 0)  layout.inputBuses.getReference (0)  = mainSetFor (inCh);
        if (layout.outputBuses.size() > 0) layout.outputBuses.getReference (0) = mainSetFor (outCh);
        return layout;
    };

    // The plugin's default main layout may be perfectly fine as it is (e.g. a surround-only unit): only
    // fall back to it if none of the candidates is accepted.
    static constexpr int candidates[][2] = { { 2, 2 }, { 1, 1 }, { 1, 2 }, { 2, 1 } };
    for (const auto& c : candidates)
    {
        auto layout = layoutFor (c[0], c[1]);
        if (p.checkBusesLayoutSupported (layout) && p.setBusesLayout (layout))
            return;
    }

    // Keep the default main layout but still switch the aux buses off when allowed.
    auto layout = p.getBusesLayout();
    for (int i = 1; i < layout.inputBuses.size(); ++i)  layout.inputBuses.getReference (i)  = Set::disabled();
    for (int i = 1; i < layout.outputBuses.size(); ++i) layout.outputBuses.getReference (i) = Set::disabled();
    if (p.checkBusesLayoutSupported (layout))
        p.setBusesLayout (layout);
}

juce::String InputPluginChain::firstUnavailablePlugin (const Preset& preset) const
{
    for (const auto& slot : preset.slots)
        if (blacklist.contains (slot.description.fileOrIdentifier) || ! formatManager.doesPluginStillExist (slot.description))
            return slot.description.name;
    return {};
}

InputPluginChain::NodeID InputPluginChain::adoptInstance (std::unique_ptr<juce::AudioPluginInstance> instance,
                                                          const PluginSlotState& slot)
{
    configureBuses (*instance);

    if (slot.state.getSize() > 0)
        instance->setStateInformation (slot.state.getData(), (int) slot.state.getSize());

    // No rebuild yet: the caller batches edits and calls connectChainInOrder() once.
    auto node = graph.addNode (std::move (instance), std::nullopt, juce::AudioProcessorGraph::UpdateKind::none);
    if (node == nullptr)
        return {};

    orderedPluginNodes.push_back (node->nodeID);
    return node->nodeID;
}

void InputPluginChain::addPluginAsync (const juce::PluginDescription& description,
                                       std::function<void (NodeID, const juce::String&)> done)
{
    if (blacklist.contains (description.fileOrIdentifier))
    {
        if (done) done ({}, "Plugin is blacklisted (it crashed the scanner)");
        return;
    }

    juce::WeakReference<InputPluginChain> weakSelf (this);

    formatManager.createPluginInstanceAsync (description, currentSampleRate, currentBlockSize,
        [weakSelf, onDone = std::move (done)] (std::unique_ptr<juce::AudioPluginInstance> instance,
                                             const juce::String& error)
        {
            auto* chain = weakSelf.get();
            if (chain == nullptr)
                return;

            if (instance == nullptr)
            {
                if (onDone) onDone ({}, error.isEmpty() ? juce::String ("Plugin failed to load") : error);
                return;
            }

            auto id = chain->adoptInstance (std::move (instance), {});
            chain->connectChainInOrder();

            if (onDone)
                onDone (id, id.uid != 0 ? juce::String() : juce::String ("Plugin could not be added to the chain"));
        });
}

InputPluginChain::NodeID InputPluginChain::addPlugin (const juce::PluginDescription& description)
{
    if (blacklist.contains (description.fileOrIdentifier))
    {
        juce::Logger::writeToLog ("InputPluginChain: refusing blacklisted plugin '" + description.name + "'");
        return {};
    }

    juce::String errorMessage;
    auto instance = formatManager.createPluginInstance (description, currentSampleRate, currentBlockSize, errorMessage);

    if (instance == nullptr)
    {
        juce::Logger::writeToLog ("InputPluginChain: failed to load '" + description.name + "': " + errorMessage);
        return {};
    }

    auto id = adoptInstance (std::move (instance), {});
    connectChainInOrder();
    return id;
}

InputPluginChain::NodeID InputPluginChain::addProcessorForTesting (std::unique_ptr<juce::AudioProcessor> processor)
{
    auto node = graph.addNode (std::move (processor), std::nullopt, juce::AudioProcessorGraph::UpdateKind::none);
    if (node == nullptr)
        return {};

    orderedPluginNodes.push_back (node->nodeID);
    connectChainInOrder();
    return node->nodeID;
}

void InputPluginChain::removePlugin (NodeID nodeId)
{
    if (onBeforeTeardown)
        onBeforeTeardown();

    graph.removeNode (nodeId, juce::AudioProcessorGraph::UpdateKind::none);
    orderedPluginNodes.erase (std::remove (orderedPluginNodes.begin(), orderedPluginNodes.end(), nodeId),
                              orderedPluginNodes.end());
    connectChainInOrder();
}

void InputPluginChain::moveUp (NodeID nodeId)
{
    auto it = std::find (orderedPluginNodes.begin(), orderedPluginNodes.end(), nodeId);
    if (it == orderedPluginNodes.end() || it == orderedPluginNodes.begin())
        return;

    std::iter_swap (it, std::prev (it));
    connectChainInOrder();
}

void InputPluginChain::moveDown (NodeID nodeId)
{
    auto it = std::find (orderedPluginNodes.begin(), orderedPluginNodes.end(), nodeId);
    if (it == orderedPluginNodes.end())
        return;
    auto next = std::next (it);
    if (next == orderedPluginNodes.end())
        return;

    std::iter_swap (it, next);
    connectChainInOrder();
}

juce::AudioProcessor* InputPluginChain::getProcessorForNode (NodeID nodeId) const
{
    if (auto node = graph.getNodeForId (nodeId))
        return node->getProcessor();
    return nullptr;
}

int InputPluginChain::getLatencySamples() const noexcept
{
    int total = 0;
    for (auto id : orderedPluginNodes)
        if (auto* p = getProcessorForNode (id))
            total += std::max (0, p->getLatencySamples());
    return total;
}

//==============================================================================
void InputPluginChain::removeAllPluginNodes()
{
    if (onBeforeTeardown && ! orderedPluginNodes.empty())
        onBeforeTeardown();

    for (auto nodeId : orderedPluginNodes)
        graph.removeNode (nodeId, juce::AudioProcessorGraph::UpdateKind::none);
    orderedPluginNodes.clear();
}

void InputPluginChain::connectChainInOrder()
{
    // Message thread only. All edits below use UpdateKind::none and a single rebuild()
    // at the end, so the audio thread only ever sees the old or the final topology --
    // never a half-wired one (each individual edit would otherwise publish a render
    // sequence of its own).
    using UK = juce::AudioProcessorGraph::UpdateKind;

    for (const auto& connection : graph.getConnections())
        graph.removeConnection (connection, UK::none);

    // Channel counts differ between plugins (PLG-H3): a mono output feeds BOTH channels of the next stage, and a mono
    // input takes channel 0 only (the guitar is dual-mono, so summing L+R would add 6 dB). Stereo to stereo as before.
    const auto channelsOf = [this] (NodeID id, bool inputs)
    {
        if (auto* proc = getProcessorForNode (id))
            return inputs ? proc->getTotalNumInputChannels() : proc->getTotalNumOutputChannels();
        return 2;
    };

    const auto connect = [&] (NodeID from, int fromChannels, NodeID to, int toChannels)
    {
        for (int ch = 0; ch < juce::jmin (2, toChannels); ++ch)
            if (fromChannels > 0)
                graph.addConnection ({ { from, juce::jmin (ch, fromChannels - 1) }, { to, ch } }, UK::none);
    };

    NodeID previous = audioInNodeId;
    int previousOut = 2;

    for (auto nodeId : orderedPluginNodes)
    {
        connect (previous, previousOut, nodeId, channelsOf (nodeId, true));
        previous = nodeId;
        previousOut = channelsOf (nodeId, false);
    }

    connect (previous, previousOut, audioOutNodeId, 2);

    graph.removeIllegalConnections (UK::none);
    graph.rebuild();
}

//==============================================================================
InputPluginChain::Preset InputPluginChain::savePreset (const juce::String& name) const
{
    Preset preset;
    preset.name = name;

    for (auto nodeId : orderedPluginNodes)
    {
        if (auto* pluginInstance = dynamic_cast<juce::AudioPluginInstance*> (getProcessorForNode (nodeId)))
        {
            PluginSlotState slot;
            slot.description = pluginInstance->getPluginDescription();
            pluginInstance->getStateInformation (slot.state);
            preset.slots.push_back (std::move (slot));
        }
    }

    return preset;
}

bool InputPluginChain::rampAndWait (float target, int timeoutMs)
{
    targetGain.store (target, std::memory_order_relaxed);

    const auto start = juce::Time::getMillisecondCounter();
    const auto blocksAtStart = blocksProcessed.load (std::memory_order_relaxed);

    for (;;)
    {
        if (publishedGain.load (std::memory_order_relaxed) == target)
            return true;

        const auto elapsed = (int) (juce::Time::getMillisecondCounter() - start);

        if (elapsed >= timeoutMs)
            return false;

        // Audio isn't running (no callback has fired): nothing to wait for.
        if (elapsed >= idleGraceMs() && blocksProcessed.load (std::memory_order_relaxed) == blocksAtStart)
            return false;

        juce::Thread::sleep (2);
    }
}

int InputPluginChain::idleGraceMs() const noexcept
{
    // A callback can legitimately take a whole block: scale with the buffer (2048 @ 44.1 kHz = 46 ms).
    const double blockMs = 1000.0 * (double) currentBlockSize / juce::jmax (1.0, currentSampleRate);
    return juce::jmax (audioIdleGraceMs, (int) (3.0 * blockMs) + 1);
}

bool InputPluginChain::waitForGraphIdle (int timeoutMs)
{
    // Caller has already stored targetGain = 0 (seq_cst). Any chunk numbered after `muteChunk` read
    // that target; if it also skipped the graph, the graph is stopped and stays stopped while muted.
    const auto muteChunk = chunksStarted.load (std::memory_order_seq_cst);
    const auto start = juce::Time::getMillisecondCounter();
    const auto blocksAtStart = blocksProcessed.load (std::memory_order_relaxed);
    const int grace = idleGraceMs();
    timeoutMs = juce::jmax (timeoutMs, 8 * grace);

    for (;;)
    {
        if ((int) (lastIdleChunk.load (std::memory_order_acquire) - muteChunk) > 0)
            return true;

        const auto elapsed = (int) (juce::Time::getMillisecondCounter() - start);

        // Audio isn't running. Its gain may never have ramped down, so force the next chunk idle, then trust
        // that only if the audio thread is not inside a chunk (e.g. stuck in a plugin): forceIdle is stored
        // before graphBusy is read and a chunk sets graphBusy before reading forceIdle (all seq_cst), so a chunk
        // we did not see as busy is guaranteed to see forceIdle. The caller clears forceIdle afterwards.
        if (elapsed >= grace && blocksProcessed.load (std::memory_order_relaxed) == blocksAtStart)
        {
            forceIdle.store (true, std::memory_order_seq_cst);
            return ! graphBusy.load (std::memory_order_seq_cst);
        }

        if (elapsed >= timeoutMs)
            return false;

        juce::Thread::sleep (1);
    }
}

bool InputPluginChain::canApplyInPlace (const Preset& preset) const
{
    if (loadInFlight.load (std::memory_order_acquire) || preset.slots.size() != orderedPluginNodes.size())
        return false;

    for (size_t i = 0; i < preset.slots.size(); ++i)
    {
        auto* instance = dynamic_cast<juce::AudioPluginInstance*> (getProcessorForNode (orderedPluginNodes[i]));

        if (instance == nullptr || ! instance->getPluginDescription().isDuplicateOf (preset.slots[i].description))
            return false;
    }

    return true;
}

struct InputPluginChain::LoadCallbacks
{
    std::function<void (int, int)> done;      // loaded, skipped
    std::function<void()> abandoned;          // superseded or chain destroyed: done will NOT be called
    std::function<void()> beforeUnmute;       // chain fully wired, still muted
    bool keepMutedOnPartial = false;          // any skipped slot: leave muted and let `done` decide (rollback)
};

void InputPluginChain::switchToPreset (const Preset& preset, std::function<void (const SwitchResult&)> done,
                                       std::function<void()> beforeUnmute)
{
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    const auto finish = [this, t0] (SwitchResult r, const std::function<void (const SwitchResult&)>& cb)
    {
        r.silentMs = juce::Time::getMillisecondCounterHiRes() - t0 + muteRampSeconds * 1000.0;
        if (cb) cb (r);
    };

    if (! canApplyInPlace (preset))
    {
        // Don't tear the working chain down for a tone that can't load: check availability first.
        int unavailable = 0;
        for (const auto& slot : preset.slots)
            if (blacklist.contains (slot.description.fileOrIdentifier) || ! formatManager.doesPluginStillExist (slot.description))
                ++unavailable;

        if (unavailable > 0)
        {
            SwitchResult r;
            r.skipped = unavailable;
            r.error = "plugin unavailable: " + firstUnavailablePlugin (preset);
            finish (r, done);
            return;
        }

        // Remember the working chain so a part-way failure can put it back.
        auto previous = std::make_shared<Preset> (savePreset ("previous"));
        const auto expected = (int) preset.slots.size();

        LoadCallbacks cb;
        cb.keepMutedOnPartial = true;
        cb.beforeUnmute = beforeUnmute;
        cb.abandoned = [done]   // must not touch `this`: the chain may be gone
        {
            SwitchResult r;
            r.superseded = true;
            r.error = "superseded";
            if (done) done (r);
        };
        cb.done = [this, finish, done, previous, expected, weak = juce::WeakReference<InputPluginChain> (this)]
                  (int loaded, int skipped)
        {
            if (weak.get() == nullptr)
                return;

            SwitchResult r;
            r.loaded = loaded;
            r.skipped = skipped;

            if (skipped == 0 && loaded == expected)
            {
                r.ok = true;
                finish (r, done);
                return;
            }

            // Partial load: roll back to the previous chain (still muted) rather than keep half a tone.
            r.error = "tone failed to load";
            LoadCallbacks undo;
            undo.done = [finish, done, r] (int, int) mutable { r.restored = true; finish (r, done); };
            undo.abandoned = [done] { SwitchResult s; s.superseded = true; s.error = "superseded"; if (done) done (s); };
            loadPresetAsyncImpl (*previous, std::move (undo));
        };
        loadPresetAsyncImpl (preset, std::move (cb));
        return;
    }

    ++loadGeneration; // supersede any async load

    // Mute and wait until the audio thread has stopped running the graph. If that can't be confirmed
    // (stalled audio thread / timeout) we must NOT touch plugin state: put the gain back and fail.
    targetGain.store (0.0f, std::memory_order_seq_cst); // seq_cst: pairs with the audio thread's chunk numbering
    if (! waitForGraphIdle (muteWaitTimeoutMs))
    {
        forceIdle.store (false, std::memory_order_release);
        targetGain.store (1.0f, std::memory_order_release);
        SwitchResult r;
        r.inPlace = true;
        r.error = "audio thread did not go idle";
        finish (r, done);
        return;
    }

    for (size_t i = 0; i < preset.slots.size(); ++i)
        if (auto* proc = getProcessorForNode (orderedPluginNodes[i]); proc != nullptr)
        {
            if (onPluginLoadBegin)
                onPluginLoadBegin (preset.slots[i].description.name);
            if (preset.slots[i].state.getSize() > 0)
                proc->setStateInformation (preset.slots[i].state.getData(), (int) preset.slots[i].state.getSize());
            if (onPluginLoadEnd)
                onPluginLoadEnd();
            proc->reset(); // flush delay/reverb tails of the previous tone so they can't bleed in on unmute
        }

    if (beforeUnmute)
        beforeUnmute();

    forceIdle.store (false, std::memory_order_release);
    targetGain.store (1.0f, std::memory_order_release);

    SwitchResult r;
    r.ok = true;
    r.inPlace = true;
    r.loaded = (int) preset.slots.size();
    finish (r, done);
}

void InputPluginChain::loadPreset (const Preset& preset)
{
    ++loadGeneration; // supersede any async load in flight
    loadInFlight.store (false, std::memory_order_release);

    // Mute before touching the graph's topology.
    rampAndWait (0.0f, muteWaitTimeoutMs);

    removeAllPluginNodes();

    for (const auto& slot : preset.slots)
    {
        if (blacklist.contains (slot.description.fileOrIdentifier))
            continue;

        juce::String errorMessage;
        auto instance = formatManager.createPluginInstance (slot.description, currentSampleRate,
                                                             currentBlockSize, errorMessage);

        if (instance == nullptr)
        {
            // Missing/uninstalled plugin: skip this slot, keep loading the rest.
            juce::Logger::writeToLog ("InputPluginChain: preset '" + preset.name + "' -- skipping missing plugin '"
                                      + slot.description.name + "': " + errorMessage);
            continue;
        }

        adoptInstance (std::move (instance), slot);
    }

    connectChainInOrder();

    // Unmute now that the new chain is fully wired; the audio thread ramps up on its own.
    targetGain.store (1.0f, std::memory_order_relaxed);
}

//==============================================================================
struct InputPluginChain::AsyncLoad
{
    Preset preset;
    size_t index = 0;
    int loaded = 0, skipped = 0;
    unsigned generation = 0;
    LoadCallbacks cb;
    juce::WeakReference<InputPluginChain> self;
};

void InputPluginChain::loadPresetAsync (const Preset& preset, std::function<void (int, int)> done)
{
    LoadCallbacks cb;
    cb.done = std::move (done);
    loadPresetAsyncImpl (preset, std::move (cb));
}

void InputPluginChain::loadPresetAsyncImpl (const Preset& preset, LoadCallbacks callbacks)
{
    auto load = std::make_shared<AsyncLoad>();
    load->preset = preset;
    load->generation = ++loadGeneration;
    load->cb = std::move (callbacks);
    load->self = this;

    loadInFlight.store (true, std::memory_order_release);
    rampAndWait (0.0f, muteWaitTimeoutMs);
    removeAllPluginNodes();
    startAsyncSlot (load);
}

void InputPluginChain::startAsyncSlot (std::shared_ptr<AsyncLoad> load)
{
    if (load->index >= load->preset.slots.size())
    {
        connectChainInOrder();

        // A partial result the caller wants to roll back stays muted and "in flight" until it decides.
        if (! (load->cb.keepMutedOnPartial && load->skipped > 0))
        {
            loadInFlight.store (false, std::memory_order_release);
            if (load->cb.beforeUnmute)
                load->cb.beforeUnmute();
            targetGain.store (1.0f, std::memory_order_release);
        }

        if (load->cb.done)
            load->cb.done (load->loaded, load->skipped);
        return;
    }

    const auto slot = load->preset.slots[load->index];

    if (blacklist.contains (slot.description.fileOrIdentifier))
    {
        ++load->skipped;
        ++load->index;
        startAsyncSlot (load);
        return;
    }

    if (onPluginLoadBegin)
        onPluginLoadBegin (slot.description.name);

    formatManager.createPluginInstanceAsync (slot.description, currentSampleRate, currentBlockSize,
        [load, slot] (std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error)
        {
            auto* chain = load->self.get();

            const auto endGuard = [&] { if (chain != nullptr && chain->onPluginLoadEnd) chain->onPluginLoadEnd(); };

            if (chain == nullptr || chain->loadGeneration.load() != load->generation)
            {
                endGuard();
                // Chain destroyed or superseded by a newer load: tell the owner so it never waits forever.
                if (load->cb.abandoned)
                    load->cb.abandoned();
                return;
            }

            if (instance == nullptr)
            {
                juce::Logger::writeToLog ("InputPluginChain: skipping missing plugin '" + slot.description.name
                                          + "': " + error);
                ++load->skipped;
            }
            else if (chain->adoptInstance (std::move (instance), slot).uid != 0)   // restores the state
                ++load->loaded;
            else
                ++load->skipped;
            endGuard();

            ++load->index;
            chain->startAsyncSlot (load);
        });
}

//==============================================================================
namespace
{
    const juce::Identifier idChain ("TONECHAIN"), idSlot ("SLOT"),
                           propName ("name"), propVersion ("version"), propDesc ("desc"), propState ("state");
}

juce::ValueTree InputPluginChain::presetToValueTree (const Preset& preset)
{
    juce::ValueTree tree (idChain);
    tree.setProperty (propVersion, 1, nullptr);
    tree.setProperty (propName, preset.name, nullptr);

    for (const auto& slot : preset.slots)
    {
        juce::ValueTree child (idSlot);

        if (auto xml = slot.description.createXml())
            child.setProperty (propDesc, xml->toString (juce::XmlElement::TextFormat().singleLine()), nullptr);

        child.setProperty (propState, slot.state.toBase64Encoding(), nullptr);
        tree.appendChild (child, nullptr);
    }

    return tree;
}

InputPluginChain::Preset InputPluginChain::presetFromValueTree (const juce::ValueTree& tree)
{
    Preset preset;

    if (! tree.isValid() || tree.getType() != idChain)
        return preset;

    preset.name = tree[propName].toString();

    for (const auto& child : tree)
    {
        if (child.getType() != idSlot)
            continue;

        PluginSlotState slot;
        auto xml = juce::parseXML (child[propDesc].toString());

        if (xml == nullptr || ! slot.description.loadFromXml (*xml))
            continue; // unreadable description: drop the slot

        slot.state.fromBase64Encoding (child[propState].toString());
        preset.slots.push_back (std::move (slot));
    }

    return preset;
}

juce::MemoryBlock InputPluginChain::presetToMemoryBlock (const Preset& preset)
{
    juce::MemoryBlock block;
    juce::MemoryOutputStream stream (block, false);
    presetToValueTree (preset).writeToStream (stream);
    return block;
}

InputPluginChain::Preset InputPluginChain::presetFromMemoryBlock (const void* data, size_t size)
{
    if (data == nullptr || size == 0)
        return {};

    return presetFromValueTree (juce::ValueTree::readFromData (data, size));
}

juce::MemoryBlock InputPluginChain::saveState (const juce::String& name) const
{
    return presetToMemoryBlock (savePreset (name));
}

void InputPluginChain::restoreState (const void* data, size_t size)
{
    loadPreset (presetFromMemoryBlock (data, size));
}

void InputPluginChain::restoreStateAsync (const void* data, size_t size, std::function<void (int, int)> done)
{
    loadPresetAsync (presetFromMemoryBlock (data, size), std::move (done));
}
