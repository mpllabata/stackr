#pragma once

#include "DrumNoteMap.h"

#include <juce_core/juce_core.h>

namespace drums
{
enum class StartMode : int { AfterCountIn = 0, WithFirstLoop = 1, OnPedal = 2 };

/** Which sound source plays the grooves: the built-in sampler, or a hosted drum plugin (docs/.../drum-plugin-design.md). */
struct InstrumentSettings
{
    bool use = false;                      ///< true = the plugin below plays the drums (false = built-in kit)
    juce::String pluginXml;                ///< the plugin's PluginDescription as XML (empty = none chosen)
    juce::String stateBase64;              ///< the plugin's own state (its kit / preset), base64
    NoteMapSetting map;                    ///< Stackr note -> plugin note

    bool hasPlugin() const noexcept { return pluginXml.isNotEmpty(); }
    juce::var toVar() const;
    static bool fromVar (const juce::var& v, InstrumentSettings& out);
    bool operator== (const InstrumentSettings& o) const noexcept
    {
        return use == o.use && pluginXml == o.pluginXml && stateBase64 == o.stateBase64 && map == o.map;
    }
};

/**
    DrumSettings -- what a Song (and a session) remembers about its drums. Pure data + JSON; every field
    has a safe default, so old files without a `drums` object load as "no drums".

    JSON: { "grooveId": "funk-02", "start": "countin" | "first" | "pedal", "fillEvery": 0 | 4 | 8,
            "level": 0..1, "kit": "muldjord", "countInOnly": false,
            "instrument": { "use": true, "plugin": "<PLUGIN .../>", "state": "<base64>", "map": "gm" | "custom", "notes": [11 ints] } }
*/
struct DrumSettings
{
    juce::String grooveId;                 ///< empty = no drums
    StartMode start = StartMode::AfterCountIn;
    int fillEvery = 0;                     ///< 0 = only on pedal, 4 or 8 bars
    float level = 0.7f;
    juce::String kitId;                    ///< empty = the library default
    bool countInOnly = false;              ///< drums play only during the count-in
    InstrumentSettings instrument;         ///< drum source: built-in kit or a hosted plugin

    bool hasGroove() const noexcept { return grooveId.isNotEmpty(); }

    juce::var toVar() const;
    /** Lenient: non-objects -> false (out untouched); bad fields fall back to defaults, ranges are clamped. */
    static bool fromVar (const juce::var& v, DrumSettings& out);

    bool operator== (const DrumSettings& o) const noexcept
    {
        return grooveId == o.grooveId && start == o.start && fillEvery == o.fillEvery
            && juce::approximatelyEqual (level, o.level) && kitId == o.kitId && countInOnly == o.countInOnly
            && instrument == o.instrument;
    }
};

const char* startModeToString (StartMode m);
StartMode startModeFromString (const juce::String& s, StartMode fallback = StartMode::AfterCountIn);
int sanitiseFillEvery (int n) noexcept;   ///< anything but 4 / 8 -> 0
} // namespace drums
