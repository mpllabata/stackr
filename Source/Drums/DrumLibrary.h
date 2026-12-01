#pragma once

#include "DrumPattern.h"
#include "DrumSampler.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <map>
#include <memory>
#include <vector>

namespace drums
{
struct KitInfo
{
    juce::String id, name, licence, credit;
    juce::File folder;
    BusPreset bus;       ///< the drum-bus macros this kit starts from
    int order = 100;     ///< pill order (the default kit is first)
};

//==============================================================================
/**
    DrumLibrary -- finds the bundled drum assets, lists grooves and kits, loads patterns and kits.
    Message / background thread only (never the audio thread).

    Layout (Assets/Drums, copied to Stackr.app/Contents/Resources/Drums):
        Patterns/index.json + GROOVE_ID.json     (tools/drums/build_patterns.py)
        Kits/KIT_ID/kit.json + samples    (tools/drums/build_kits.py)
        CREDITS.md, LICENSES/
    loadKit() is the only heavy call (decode + resample every sample): run it on a background thread and
    hand the result to DrumEngine::publishKit().
*/
class DrumLibrary
{
public:
    explicit DrumLibrary (juce::File assetsRoot);

    /** Bundle Resources/Drums when running as an app, else (Debug/dev builds only) the source-tree Assets/Drums
        (STACKR_DRUMS_DIR). Release builds never carry a source path (APP-L13): no bundle = a non-existent root. */
    static juce::File findAssetsRoot();

    /** Pure resolution behind findAssetsRoot(): the bundled Resources/Drums of `appFile` when it holds the pattern index,
        else `devFallbackDir` (empty = none, returns an empty File). */
    static juce::File resolveAssetsRoot (const juce::File& appFile, const juce::String& devFallbackDir);

    /** Reads Patterns/index.json and the kit folders. false if the pattern index is unusable (the library is then empty). */
    bool reload (juce::String* error = nullptr);

    const std::vector<GrooveInfo>& grooves() const noexcept { return grooveInfos; }
    const std::vector<KitInfo>& kits() const noexcept { return kitInfos; }
    const GrooveInfo* findInfo (const juce::String& id) const;
    const KitInfo* findKit (const juce::String& id) const;
    /** Kit id to use for `wanted` (falls back to the first kit; "" when there are none). */
    juce::String resolveKitId (const juce::String& wanted) const;
    juce::File root() const { return rootDir; }

    /** Parsed groove (cached). nullptr if the id is unknown or its file is unusable. Not thread-safe: message thread. */
    std::shared_ptr<const Groove> loadGroove (const juce::String& id, juce::String* error = nullptr);

    /** Builds a Kit with every sample preloaded as float at `targetSampleRate`. Thread-safe (own format manager).
        nullptr + error on any problem (missing file, too large, bad json). */
    std::unique_ptr<Kit> loadKit (const juce::String& kitId, double targetSampleRate, juce::String* error = nullptr) const;

    /** Kit.json parser used by loadKit (exposed for tests): builds the structure and asks `loadSample` for audio. */
    using SampleLoader = std::function<bool (const juce::String& fileName, Sample& out)>;
    static std::unique_ptr<Kit> buildKit (const juce::var& kitJson, const SampleLoader& loadSample, double sampleRate, juce::String* error);

    /** Total samples allowed in a kit (guards against absurd files): ~128 MB of float stereo (about 6 minutes at 44.1 kHz). */
    static constexpr int64_t kMaxKitFrames = 128LL * 1024 * 1024 / 8;

private:
    juce::File rootDir;
    std::vector<GrooveInfo> grooveInfos;
    std::vector<KitInfo> kitInfos;
    std::map<juce::String, std::shared_ptr<const Groove>> cache;
};
} // namespace drums
