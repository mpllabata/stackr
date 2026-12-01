#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "InputPluginChain.h"
#include "PluginIdentity.h"

#include <algorithm>
#include <vector>

//==============================================================================
/**
    Pure, testable decisions behind the tone strip's plugin picker (B4): which scanned plugins are offered,
    how the chosen plugin is remembered, the load crash guard, and the bypass crossfade. No UI in here.
*/
namespace tonechain
{
    // Settings keys (the chain state blobs themselves are written by ToneStrip as before).
    inline const char* const keyState    = "toneChainState";
    inline const char* const keyBypassed = "toneChainBypassed";
    inline const char* const keyPluginId = "toneChainPluginId";   // PluginDescription::createIdentifierString()
    inline const char* const keyLoading  = "toneChainLoading";    // crash-guard marker (value: plugin name)

    using plugin_identity::pluginId;
    using plugin_identity::indexOfId;

    /** The effects the user may put in the tone chain: scanned, not an instrument, not blacklisted. Sorted by name. */
    inline std::vector<juce::PluginDescription> pickableEffects (const juce::KnownPluginList& known,
                                                                 const pluginscan::Blacklist& blacklist)
    {
        std::vector<juce::PluginDescription> out;
        for (const auto& d : known.getTypes())
            if (! d.isInstrument && ! blacklist.contains (d.fileOrIdentifier))
                out.push_back (d);

        std::sort (out.begin(), out.end(), [] (const auto& a, const auto& b)
        {
            const int c = a.name.compareIgnoreCase (b.name);
            return c != 0 ? c < 0 : a.pluginFormatName < b.pluginFormatName;
        });
        return out;
    }

    inline bool isGuitarRig (const juce::PluginDescription& d) { return d.name.startsWithIgnoreCase ("Guitar Rig"); }

    /** Guitar Rig (Pro or Player: both install as "Guitar Rig 7") among `effects`, AudioUnit preferred (the old order). */
    inline const juce::PluginDescription* findGuitarRig (const std::vector<juce::PluginDescription>& effects)
    {
        const juce::PluginDescription* vst3 = nullptr;
        for (const auto& d : effects)
        {
            if (! isGuitarRig (d))
                continue;
            if (d.pluginFormatName == "AudioUnit")
                return &d;
            if (vst3 == nullptr)
                vst3 = &d;
        }
        return vst3;
    }

    //==========================================================================
    // Persistence

    inline InputPluginChain::Preset savedPreset (juce::PropertiesFile& settings)
    {
        juce::MemoryBlock block;
        if (! block.fromBase64Encoding (settings.getValue (keyState)) || block.getSize() == 0)
            return {};
        return InputPluginChain::presetFromMemoryBlock (block.getData(), block.getSize());
    }

    /** Name of the saved chain's first plugin ("" when nothing is saved) -- for "missing: <name>". */
    inline juce::String savedPluginName (juce::PropertiesFile& settings)
    {
        const auto p = savedPreset (settings);
        return p.slots.empty() ? juce::String() : p.slots.front().description.name;
    }

    /** Identifier of the remembered plugin. Settings written before the picker (GR7 only) have just the state
        blob: the id is derived from the plugin description stored in it and written back (migration), so the chain
        restores exactly as before. */
    inline juce::String savedPluginId (juce::PropertiesFile& settings)
    {
        auto id = settings.getValue (keyPluginId);
        if (id.isNotEmpty())
            return id;

        const auto preset = savedPreset (settings);
        if (preset.slots.empty())
            return {};

        id = pluginId (preset.slots.front().description);
        settings.setValue (keyPluginId, id);
        return id;
    }

    /** Writes the current chain. With no plugin loaded the saved chain is KEPT while `keepSavedWhenEmpty` (the plugin
        is missing/blocked/skipped, not removed by the user) so one unrelated save can't erase it (PLG-M4). */
    inline void saveChain (juce::PropertiesFile& settings, bool hasPlugin, const juce::MemoryBlock& state,
                           const juce::String& id, bool bypassed, bool keepSavedWhenEmpty)
    {
        if (hasPlugin)
        {
            settings.setValue (keyState, state.toBase64Encoding());
            settings.setValue (keyPluginId, id);
            settings.setValue (keyBypassed, bypassed);
        }
        else if (! keepSavedWhenEmpty)
        {
            settings.removeValue (keyState);
            settings.removeValue (keyPluginId);
            settings.removeValue (keyBypassed);
        }

        settings.saveIfNeeded();
    }

    //==========================================================================
    /** Crash guard for loading / restoring the guitar plugin (PLG-H2; same idea as the drum plugin's marker). A marker
        is written before the plugin loads and removed once it is up. If the app dies in between, the next launch finds
        the marker and starts with the chain bypassed instead of crash-looping. */
    class LoadGuard
    {
    public:
        explicit LoadGuard (juce::PropertiesFile* p) : props (p) {}

        void arm (const juce::String& pluginName)
        {
            if (props == nullptr) return;
            props->setValue (keyLoading, pluginName.isEmpty() ? juce::String ("plugin") : pluginName);
            props->saveIfNeeded();   // must hit the disk before the plugin code runs
        }

        void disarm()
        {
            if (props == nullptr) return;
            props->removeValue (keyLoading);
            props->saveIfNeeded();
        }

        /** Startup: the name of the plugin that was loading when the app last ended ("" = clean). Clears the marker. */
        static juce::String takeStale (juce::PropertiesFile& settings)
        {
            const auto name = settings.getValue (keyLoading);
            if (name.isNotEmpty())
            {
                settings.removeValue (keyLoading);
                settings.saveIfNeeded();
            }
            return name;
        }

    private:
        juce::PropertiesFile* props;
    };

    //==========================================================================
    /** Short crossfade between the raw guitar and the plugin chain's mono output, so toggling bypass neither clicks nor
        cuts a tail (PLG-M1). Audio thread only; no allocation. The chain keeps running while the fade is audible. */
    class BypassCrossfade
    {
    public:
        static constexpr double fadeSeconds = 0.010;

        void prepare (double sampleRate, bool startWet = false) noexcept
        {
            step = (float) (1.0 / juce::jmax (1.0, fadeSeconds * sampleRate));
            mix = startWet ? 1.0f : 0.0f;   // a device restart with the chain on must not fade in from raw
            align = mix;
        }

        /** True while the chain must run: wanted, or still audible in the fade-out. */
        bool needsChain (bool wantWet) const noexcept { return wantWet || mix > 0.0f; }
        /** Fully dry and staying dry: loop input is the raw guitar, byte for byte. */
        bool isDry (bool wantWet) const noexcept { return ! wantWet && mix <= 0.0f; }

        /** wet[i] = mix*wet[i] + (1-mix)*dry[i], with mix ramping towards wantWet. dry may be null (= silence). */
        void apply (const float* dry, float* wet, int n, bool wantWet) noexcept
        {
            const float target = wantWet ? 1.0f : 0.0f;
            for (int i = 0; i < n; ++i)
            {
                if (mix < target)      mix = juce::jmin (target, mix + step);
                else if (mix > target) mix = juce::jmax (target, mix - step);

                wet[i] = mix * wet[i] + (dry != nullptr ? (1.0f - mix) * dry[i] : 0.0f);
            }
        }

        /** True while the dry leg is not (yet / any more) the raw input: the delay-aligned dry leg is still faded in. */
        bool isAligning() const noexcept { return align > 0.0f; }

        /** B5: like apply(), but the dry leg is the raw input blended towards `delayedDry` (raw delayed by the chain latency)
            by a second, equally short ramp: delayedDry is used from the moment the chain starts fading in until the
            chain has faded out, then fades back to raw. Output is out[i] = mix*wet[i] + (1-mix)*dryLeg[i]; no step at
            either end (the P-sample jump between delayed and raw dry is crossfaded instead). `wet` may be null while
            the chain is not running (mix == 0) and may alias `out`. raw / delayedDry may be null (= silence). */
        void applyAligned (const float* raw, const float* delayedDry, const float* wet, float* out, int n, bool wantWet) noexcept
        {
            const float target = wantWet ? 1.0f : 0.0f;
            for (int i = 0; i < n; ++i)
            {
                if (mix < target)      mix = juce::jmin (target, mix + step);
                else if (mix > target) mix = juce::jmax (target, mix - step);

                const float alignTarget = (wantWet || mix > 0.0f) ? 1.0f : 0.0f;
                if (align < alignTarget)      align = juce::jmin (alignTarget, align + step);
                else if (align > alignTarget) align = juce::jmax (alignTarget, align - step);

                const float r = raw != nullptr ? raw[i] : 0.0f;
                const float d = delayedDry != nullptr ? delayedDry[i] : 0.0f;
                const float dry = r + align * (d - r);
                out[i] = wet != nullptr ? mix * wet[i] + (1.0f - mix) * dry : dry;
            }
        }

        float getMix() const noexcept { return mix; }

    private:
        float mix = 0.0f;
        float align = 0.0f;
        float step = 0.01f;
    };

    //==========================================================================
    /** Delays the raw (dry) guitar by the chain's reported latency while the bypass crossfade is audible (up to the ring size set in prepare(); a larger delay is clamped), so the dry and
        wet legs of the fade are time-aligned (no comb filtering; B5). The ring is fed every block, so it already holds
        history when a fade starts. Audio thread only; allocation only in prepare(). */
    class DryDelay
    {
    public:
        void prepare (int maxDelaySamples, int maxBlock)
        {
            ring.assign ((size_t) (juce::jmax (0, maxDelaySamples) + juce::jmax (1, maxBlock) + 1), 0.0f);
            write = 0;
        }

        /** Appends n input samples (null = silence). */
        void push (const float* in, int n) noexcept
        {
            const int size = (int) ring.size();
            for (int i = 0; i < n && size > 0; ++i)
            {
                ring[(size_t) write] = in != nullptr ? in[i] : 0.0f;
                if (++write == size) write = 0;
            }
        }

        /** After push(in, n): dst[i] = in[i] delayed by `delay` samples (clamped to what the ring can hold). */
        void read (float* dst, int n, int delay) const noexcept
        {
            const int size = (int) ring.size();
            if (size <= n) { for (int i = 0; i < n; ++i) dst[i] = 0.0f; return; }
            const int d = juce::jlimit (0, size - n - 1, delay);
            int idx = ((write - n - d) % size + size) % size;
            for (int i = 0; i < n; ++i)
            {
                dst[i] = ring[(size_t) idx];
                if (++idx == size) idx = 0;
            }
        }

    private:
        std::vector<float> ring;
        int write = 0;
    };
}
