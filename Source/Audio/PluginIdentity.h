#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <vector>

/** Plugin identity helpers shared by the tone picker and the drums page (header-only, no engine dependencies). */
namespace plugin_identity
{
    /** Stable identity of a plugin across rescans/relaunches (format + name + file/uid), never the display name alone:
        the AU and the VST3 of one plug-in share a name but have different identifiers. */
    inline juce::String pluginId (const juce::PluginDescription& d) { return d.createIdentifierString(); }

    /** Index of the plugin whose identifier is `id` (-1 if none or `id` is empty). */
    inline int indexOfId (const std::vector<juce::PluginDescription>& list, const juce::String& id)
    {
        if (id.isEmpty())
            return -1;
        for (size_t i = 0; i < list.size(); ++i)
            if (pluginId (list[i]) == id)
                return (int) i;
        return -1;
    }
}
