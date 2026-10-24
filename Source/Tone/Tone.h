#pragma once

#include "../Audio/InputPluginChain.h"

/** A Stackr tone: a named snapshot of the whole plugin chain (descriptions + state blobs). */
struct Tone
{
    juce::String id;            ///< stable unique id (Uuid string); the list refers to tones by id
    juce::String name;
    bool bypassed = false;      ///< chain bypass flag at capture time
    juce::int64 createdMs = 0;
    InputPluginChain::Preset preset;
};
