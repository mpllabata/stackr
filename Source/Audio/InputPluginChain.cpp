#include "InputPluginChain.h"

namespace
{
    // Mute-swap-unmute ramp time (TONE-CHAIN-ARCHITECTURE.md §5): long enough to be
    // inaudible as a click, short enough that a preset switch doesn't feel laggy.
    constexpr int   muteRampWaitMs = 20;
    constexpr float gainSmoothingPerSample = 0.0015f; // ~ a few ms time constant at 48kHz
}

//==============================================================================
InputPluginChain::InputPluginChain()
{
    juce::addDefaultFormatsToManager (formatManager);

    using IOProcessor = juce::AudioProcessorGraph::AudioGraphIOProcessor;
    audioInNodeId  = graph.addNode (std::make_unique<IOProcessor> (IOProcessor::audioInputNode))->nodeID;
    audioOutNodeId = graph.addNode (std::make_unique<IOProcessor> (IOProcessor::audioOutputNode))->nodeID;
}

InputPluginChain::~InputPluginChain() = default;

//==============================================================================
void InputPluginChain::prepare (double sampleRate, int blockSize)
{
    currentSampleRate = sampleRate;
    currentBlockSize  = blockSize;

    graph.setPlayConfigDetails (2, 2, sampleRate, blockSize);
    graph.prepareToPlay (sampleRate, blockSize);

    // Fresh graph starts silent -- no click on the very first block.
    currentGain = 1.0f;
    targetGain.store (1.0f, std::memory_order_relaxed);

    scratchBuffer.setSize (2, blockSize, false, false, true);

    connectChainInOrder();
}

//==============================================================================
void InputPluginChain::processBlock (const float* inputMono, float* const* outputStereo, int numSamples) noexcept
{
    jassert (numSamples <= scratchBuffer.getNumSamples());

    // Duplicate mono guitar input to both channels feeding the graph.
    auto* l = scratchBuffer.getWritePointer (0);
    auto* r = scratchBuffer.getWritePointer (1);

    if (inputMono != nullptr)
    {
        juce::FloatVectorOperations::copy (l, inputMono, numSamples);
        juce::FloatVectorOperations::copy (r, inputMono, numSamples);
    }
    else
    {
        juce::FloatVectorOperations::clear (l, numSamples);
        juce::FloatVectorOperations::clear (r, numSamples);
    }

    // Hosted third-party plugin code runs inside this call -- deliberate,
    // accepted exception to the app's normal RT guarantee (see class doc).
    graph.processBlock (scratchBuffer, scratchMidi);

    // Mute-swap-unmute: smooth towards whatever the message thread last requested.
    const float target = targetGain.load (std::memory_order_relaxed);

    for (int i = 0; i < numSamples; ++i)
    {
        currentGain += (target - currentGain) * gainSmoothingPerSample;
        l[i] *= currentGain;
        r[i] *= currentGain;
    }

    if (outputStereo[0] != nullptr) juce::FloatVectorOperations::copy (outputStereo[0], l, numSamples);
    if (outputStereo[1] != nullptr) juce::FloatVectorOperations::copy (outputStereo[1], r, numSamples);
}

//==============================================================================
void InputPluginChain::scanForPlugins()
{
    // NOTE: in-process scan for this first pass -- see class doc. A crashing
    // plugin here can take down the app during discovery; that hardening
    // (out-of-process scan, matching TONE-CHAIN-ARCHITECTURE.md §5) is tracked
    // as follow-up work, not yet implemented.
    for (auto* format : formatManager.getFormats())
    {
        juce::PluginDirectoryScanner scanner (knownPluginList, *format,
                                              format->getDefaultLocationsToSearch(),
                                              true, // recursive
                                              juce::File(), // dead-man's-pedal file: none for now
                                              true); // allow async

        juce::String pluginBeingScanned;
        while (scanner.scanNextFile (true, pluginBeingScanned))
        {
        }
    }
}

//==============================================================================
InputPluginChain::NodeID InputPluginChain::addPlugin (const juce::PluginDescription& description)
{
    juce::String errorMessage;
    auto instance = formatManager.createPluginInstance (description, currentSampleRate, currentBlockSize, errorMessage);

    if (instance == nullptr)
    {
        juce::Logger::writeToLog ("InputPluginChain: failed to load '" + description.name + "': " + errorMessage);
        return {};
    }

    instance->enableAllBuses();

    auto node = graph.addNode (std::move (instance));
    if (node == nullptr)
        return {};

    orderedPluginNodes.push_back (node->nodeID);
    connectChainInOrder();
    return node->nodeID;
}

void InputPluginChain::removePlugin (NodeID nodeId)
{
    graph.removeNode (nodeId);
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
    if (auto* node = graph.getNodeForId (nodeId))
        return node->getProcessor();
    return nullptr;
}

//==============================================================================
void InputPluginChain::removeAllPluginNodes()
{
    for (auto nodeId : orderedPluginNodes)
        graph.removeNode (nodeId);
    orderedPluginNodes.clear();
}

void InputPluginChain::connectChainInOrder()
{
    graph.removeIllegalConnections();

    // Disconnect everything downstream of the I/O nodes and plugin nodes so we can
    // re-wire cleanly in the new order -- simplest correct approach for a short chain;
    // this is message-thread-only bookkeeping, never called from processBlock.
    for (const auto& connection : graph.getConnections())
        graph.removeConnection (connection);

    NodeID previous = audioInNodeId;

    for (auto nodeId : orderedPluginNodes)
    {
        for (int ch = 0; ch < 2; ++ch)
            graph.addConnection ({ { previous, ch }, { nodeId, ch } });

        previous = nodeId;
    }

    for (int ch = 0; ch < 2; ++ch)
        graph.addConnection ({ { previous, ch }, { audioOutNodeId, ch } });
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

void InputPluginChain::rampTo (float target, int waitMs)
{
    targetGain.store (target, std::memory_order_relaxed);
    juce::Thread::sleep (waitMs);
}

void InputPluginChain::loadPreset (const Preset& preset)
{
    // Mute before touching the graph's topology.
    rampTo (0.0f, muteRampWaitMs);

    removeAllPluginNodes();

    for (const auto& slot : preset.slots)
    {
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

        instance->enableAllBuses();
        instance->setStateInformation (slot.state.getData(), (int) slot.state.getSize());

        if (auto node = graph.addNode (std::move (instance)))
            orderedPluginNodes.push_back (node->nodeID);
    }

    connectChainInOrder();

    // Unmute now that the new chain is fully wired.
    rampTo (1.0f, muteRampWaitMs);
}
