#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <algorithm>
#include <vector>

/**
    ChannelSelect (APP-H2) - pure helpers for the guitar-input / output-pair picker on the Audio page.

    Design: the engine always records the FIRST channel JUCE hands the callback (inputChannelData[0]). The picker makes
    that the user's channel by activating exactly that device channel in the AudioDeviceSetup (`inputChannels` = one bit,
    `useDefaultInputChannels = false`). JUCE's CoreAudio device then delivers only the active channels, compacted in
    order, so the callback stays untouched and real-time safe (no extra index to publish or read). The chosen channel is
    persisted with the rest of the device state (audioDeviceState XML: inputChannels / outputChannels), so a saved setup
    that predates the picker (default channels = first input, outputs 1/2) keeps working unchanged.
*/
namespace channelselect
{
    using Setup = juce::AudioDeviceManager::AudioDeviceSetup;

    /** The input channel the engine will record, as a 0-based device channel: lowest active bit; default setup = 0. */
    inline int chosenInput (const Setup& s)
    {
        if (s.useDefaultInputChannels)
            return 0;
        const int first = s.inputChannels.findNextSetBit (0);
        return first < 0 ? 0 : first;
    }

    /** Put exactly `channel` (0-based) in the setup as the only input channel. */
    inline void applyInput (Setup& s, int channel)
    {
        s.useDefaultInputChannels = false;
        s.inputChannels.clear();
        s.inputChannels.setBit (std::max (0, channel));
    }

    /** Output pairs offered for a device with `numOutputs` channels: pair p = channels 2p and 2p+1 (a last odd channel is
        a single). */
    inline int numOutputPairs (int numOutputs) { return (std::max (0, numOutputs) + 1) / 2; }

    inline juce::BigInteger outputPairMask (int pair, int numOutputs)
    {
        juce::BigInteger m;
        const int first = std::max (0, pair) * 2;
        m.setBit (first);
        if (first + 1 < numOutputs)
            m.setBit (first + 1);
        return m;
    }

    /** Which pair the setup's outputs are, or -1 when they are not exactly one of the offered pairs. Default = pair 0. */
    inline int chosenOutputPair (const Setup& s, int numOutputs)
    {
        if (s.useDefaultOutputChannels)
            return 0;
        for (int p = 0; p < numOutputPairs (numOutputs); ++p)
            if (s.outputChannels == outputPairMask (p, numOutputs))
                return p;
        return -1;
    }

    inline void applyOutputPair (Setup& s, int pair, int numOutputs)
    {
        s.useDefaultOutputChannels = false;
        s.outputChannels = outputPairMask (pair, numOutputs);
    }

    /** Make a (possibly stale) setup valid for a device with these channel counts. Input bits beyond the count are dropped;
        none left = first input. Output bits likewise; none left = default outputs (1/2). Returns true if it changed. */
    inline bool clampToDevice (Setup& s, int numInputs, int numOutputs)
    {
        bool changed = false;
        if (! s.useDefaultInputChannels && numInputs > 0)
        {
            Setup before = s;
            for (int ch = std::max (0, numInputs); ch <= s.inputChannels.getHighestBit(); ++ch)
                s.inputChannels.clearBit (ch);
            if (s.inputChannels.isZero())
                applyInput (s, 0);
            changed = changed || s.inputChannels != before.inputChannels;
        }
        if (! s.useDefaultOutputChannels && numOutputs > 0)
        {
            const auto before = s.outputChannels;
            for (int ch = numOutputs; ch <= s.outputChannels.getHighestBit(); ++ch)
                s.outputChannels.clearBit (ch);
            if (s.outputChannels.isZero())
                s.useDefaultOutputChannels = true;
            changed = changed || s.outputChannels != before;
        }
        return changed;
    }

    /** What JUCE's CoreAudio callback receives for a setup: only the active input channels, in device order. `allInputs`
        is one signal per device input channel. Test helper that models the delivery contract the picker relies on. */
    inline std::vector<const float*> deliveredInputs (const std::vector<const float*>& allInputs, const Setup& s)
    {
        std::vector<const float*> out;
        for (int ch = 0; ch < (int) allInputs.size(); ++ch)
            if (s.useDefaultInputChannels ? out.empty() : s.inputChannels[ch])
                out.push_back (allInputs[(size_t) ch]);
        return out;
    }

    inline juce::String pairLabel (int pair, int numOutputs)
    {
        const int a = pair * 2 + 1;
        return (a + 1 <= numOutputs) ? "Outputs " + juce::String (a) + " + " + juce::String (a + 1)
                                     : "Output " + juce::String (a);
    }
}
