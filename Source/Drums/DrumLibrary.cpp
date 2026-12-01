#include "DrumLibrary.h"

#include <algorithm>
#include <cmath>
#include <vector>

#ifndef STACKR_DRUMS_DIR
 #define STACKR_DRUMS_DIR ""
#endif

namespace drums
{
namespace
{
    bool safeName (const juce::String& n)
    {
        return n.isNotEmpty() && ! n.containsAnyOf ("/\\:") && ! n.startsWith (".");
    }

    float unit (const juce::var& v, float fallback)
    {
        return (v.isDouble() || v.isInt()) ? juce::jlimit (0.0f, 1.0f, (float) (double) v) : fallback;
    }

    BusPreset parseBusPreset (const juce::var& v)
    {
        BusPreset b;
        if (v.isObject())
        {
            b.room = unit (v["room"], b.room);
            b.punch = unit (v["punch"], b.punch);
            b.tone = unit (v["tone"], b.tone);
        }
        return b;
    }
}

DrumLibrary::DrumLibrary (juce::File assetsRoot) : rootDir (std::move (assetsRoot)) {}

juce::File DrumLibrary::resolveAssetsRoot (const juce::File& appFile, const juce::String& devFallbackDir)
{
    const auto bundled = appFile.getChildFile ("Contents/Resources/Drums");
    if (bundled.getChildFile ("Patterns/index.json").existsAsFile())
        return bundled;
    return devFallbackDir.isEmpty() ? juce::File() : juce::File (devFallbackDir);
}

juce::File DrumLibrary::findAssetsRoot()
{
    // APP-L13: the source-tree fallback only exists in Debug/dev builds (the app target defines STACKR_DRUMS_DIR for
    // Debug only); a Release binary carries no absolute source path.
#if defined(STACKR_DRUMS_DIR) && ! defined(STACKR_RELEASE_BUILD)
    const juce::String devDir (STACKR_DRUMS_DIR);
#else
    const juce::String devDir;
#endif
    return resolveAssetsRoot (juce::File::getSpecialLocation (juce::File::currentApplicationFile), devDir);
}

bool DrumLibrary::reload (juce::String* error)
{
    grooveInfos.clear();
    kitInfos.clear();
    cache.clear();

    const auto indexFile = rootDir.getChildFile ("Patterns/index.json");
    if (! indexFile.existsAsFile())
    {
        if (error != nullptr) *error = "Drum patterns not found";
        return false;
    }
    if (! parseIndex (indexFile.loadFileAsString(), grooveInfos, error))
        return false;

    const auto kitsDir = rootDir.getChildFile ("Kits");
    for (const auto& d : kitsDir.findChildFiles (juce::File::findDirectories, false))
    {
        juce::var j;
        if (juce::JSON::parse (d.getChildFile ("kit.json").loadFileAsString(), j).failed() || ! j.isObject()
            || j["format"].toString() != "stackr-kit")
            continue;
        KitInfo k;
        k.id = j["id"].toString();
        if (! safeName (k.id))
            continue;
        k.name = j["name"].toString().isNotEmpty() ? j["name"].toString() : k.id;
        k.licence = j["licence"].toString();
        k.credit = j["credit"].toString();
        k.folder = d;
        k.bus = parseBusPreset (j["bus"]);
        k.order = j["order"].isInt() ? (int) j["order"] : 100;
        kitInfos.push_back (std::move (k));
    }
    // kit.json "order" (the studio kit, the default, is 0), then by id.
    std::sort (kitInfos.begin(), kitInfos.end(), [] (const KitInfo& a, const KitInfo& b)
               { return a.order != b.order ? a.order < b.order : a.id.compareNatural (b.id) < 0; });
    return true;
}

const GrooveInfo* DrumLibrary::findInfo (const juce::String& id) const
{
    for (const auto& g : grooveInfos)
        if (g.id == id)
            return &g;
    return nullptr;
}

const KitInfo* DrumLibrary::findKit (const juce::String& id) const
{
    for (const auto& k : kitInfos)
        if (k.id == id)
            return &k;
    return nullptr;
}

juce::String DrumLibrary::resolveKitId (const juce::String& wanted) const
{
    if (findKit (wanted) != nullptr)
        return wanted;
    return kitInfos.empty() ? juce::String() : kitInfos.front().id;
}

std::shared_ptr<const Groove> DrumLibrary::loadGroove (const juce::String& id, juce::String* error)
{
    if (auto it = cache.find (id); it != cache.end())
        return it->second;
    const auto* info = findInfo (id);
    if (info == nullptr || ! safeName (info->file))
    {
        if (error != nullptr) *error = "Unknown groove";
        return nullptr;
    }
    const auto f = rootDir.getChildFile ("Patterns").getChildFile (info->file);
    if (! f.existsAsFile() || f.getSize() > 4 * 1024 * 1024)
    {
        if (error != nullptr) *error = "Groove file missing";
        return nullptr;
    }
    auto g = std::make_shared<Groove>();
    if (! parseGroove (f.loadFileAsString(), *g, error))
        return nullptr;
    if (g->id != info->id)
    {
        if (error != nullptr) *error = "Groove id mismatch";
        return nullptr;
    }
    cache[id] = g;
    return g;
}

//==============================================================================
std::unique_ptr<Kit> DrumLibrary::buildKit (const juce::var& j, const SampleLoader& loadSample, double sampleRate,
                                            juce::String* error)
{
    auto fail = [&] (const char* m) -> std::unique_ptr<Kit>
    {
        if (error != nullptr) *error = m;
        return nullptr;
    };
    if (! j.isObject() || j["format"].toString() != "stackr-kit")
        return fail ("not a kit file");
    const auto* pieces = j["pieces"].getArray();
    if (pieces == nullptr || pieces->isEmpty())
        return fail ("kit has no pieces");

    auto kit = std::make_unique<Kit>();
    kit->id = j["id"].toString().toStdString();
    kit->name = j["name"].toString().toStdString();
    kit->sampleRate = sampleRate;

    std::map<juce::String, int> indexByFile;
    int64_t frames = 0;
    for (const auto& pj : *pieces)
    {
        if (! pj.isObject())
            continue;
        const auto noteV = pj["note"];
        if (! (noteV.isInt() || noteV.isInt64()) || (int) noteV < 0 || (int) noteV > 127)
            continue;
        Piece p;
        p.note = (int) noteV;
        const int cg = (int) pj["chokeGroup"];
        p.chokeGroup = (cg == HAT_GROUP || cg == CRASH_GROUP) ? cg : NO_GROUP;
        const auto rv = pj["releaseMs"];
        p.releaseMs = (rv.isDouble() || rv.isInt()) ? juce::jlimit (2.0f, 1000.0f, (float) (double) rv) : 8.0f;
        const auto gv = pj["gain"];
        p.gain = (gv.isDouble() || gv.isInt()) ? juce::jlimit (0.05f, 4.0f, (float) (double) gv) : 1.0f;
        if (const auto* layers = pj["layers"].getArray())
        {
            for (const auto& lj : *layers)
            {
                Layer l;
                const auto mv = lj["maxVelocity"];
                l.maxVelocity = (mv.isInt() || mv.isInt64()) ? juce::jlimit (1, 127, (int) mv) : 127;
                if (const auto* files = lj["files"].getArray())
                {
                    for (const auto& fv : *files)
                    {
                        const auto name = fv.toString();
                        if (! safeName (name))
                            continue;
                        auto it = indexByFile.find (name);
                        if (it == indexByFile.end())
                        {
                            Sample s;
                            if (! loadSample (name, s) || s.left.empty() || s.right.size() != s.left.size())
                                return fail ("could not load a kit sample");
                            frames += s.length();
                            if (frames > kMaxKitFrames)
                                return fail ("kit too large");
                            it = indexByFile.emplace (name, kit->addSample (std::move (s))).first;
                        }
                        l.samples.push_back (it->second);
                    }
                }
                if (! l.samples.empty())
                    p.layers.push_back (std::move (l));
            }
        }
        std::sort (p.layers.begin(), p.layers.end(), [] (const Layer& a, const Layer& b) { return a.maxVelocity < b.maxVelocity; });
        if (! p.layers.empty())
        {
            p.layers.back().maxVelocity = 127;   // the loudest layer always catches the rest
            kit->addPiece (std::move (p));
        }
    }
    if (! kit->valid())
        return fail ("kit has no playable pieces");
    kit->bus = parseBusPreset (j["bus"]);
    normaliseKit (*kit);
    return kit;
}

std::unique_ptr<Kit> DrumLibrary::loadKit (const juce::String& kitId, double targetRate, juce::String* error) const
{
    const auto* info = findKit (kitId);
    if (info == nullptr)
    {
        if (error != nullptr) *error = "Unknown kit";
        return nullptr;
    }
    juce::var j;
    if (juce::JSON::parse (info->folder.getChildFile ("kit.json").loadFileAsString(), j).failed())
    {
        if (error != nullptr) *error = "kit.json unreadable";
        return nullptr;
    }

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const auto folder = info->folder;
    auto loader = [&] (const juce::String& name, Sample& out) -> bool
    {
        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (folder.getChildFile (name)));
        if (r == nullptr || r->lengthInSamples <= 0 || r->lengthInSamples > 20 * 48000 || r->numChannels < 1
            || r->sampleRate < 8000.0)
            return false;
        const int len = (int) r->lengthInSamples;
        const bool sameRate = std::abs (r->sampleRate - targetRate) < 0.5;
        // Decode straight into the final vectors when no resampling is needed (no temporary copy of the kit in RAM).
        std::vector<float> a ((size_t) len), b;
        if (r->numChannels > 1)
            b.resize ((size_t) len);
        float* dst[2] = { a.data(), r->numChannels > 1 ? b.data() : nullptr };
        if (! r->read (dst, r->numChannels > 1 ? 2 : 1, 0, len))
            return false;
        if (b.empty())
            b = a;
        if (sameRate)
        {
            out.left = std::move (a);
            out.right = std::move (b);
            return true;
        }
        const float* l = a.data();
        const float* rch = b.data();
        const double ratio = r->sampleRate / targetRate;
        const int outLen = (int) std::ceil ((double) len / ratio);

        // Interpolator input: zero-padded (it reads ahead of outLen * ratio), and low-passed first when
        // downsampling so nothing above the new Nyquist folds back.
        const int padded = (int) std::ceil ((double) outLen * ratio) + 32;
        std::vector<float> inL ((size_t) padded, 0.0f), inR ((size_t) padded, 0.0f);
        std::copy (l, l + len, inL.begin());
        std::copy (rch, rch + len, inR.begin());
        if (ratio > 1.0)
        {
            const double fc = 0.45 * targetRate;               // Hz, relative to the source rate below
            const float a = (float) (1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * fc / r->sampleRate));
            for (auto* ch : { &inL, &inR })
                for (int pass = 0; pass < 4; ++pass)          // 4 cascaded one-poles ~ 24 dB/oct
                {
                    float y = 0.0f;
                    for (auto& x : *ch)
                    {
                        y += a * (x - y);
                        x = y;
                    }
                }
        }
        out.left.assign ((size_t) outLen, 0.0f);
        out.right.assign ((size_t) outLen, 0.0f);
        juce::LagrangeInterpolator interpL, interpR;
        interpL.process (ratio, inL.data(), out.left.data(), outLen);
        interpR.process (ratio, inR.data(), out.right.data(), outLen);
        return true;
    };
    return buildKit (j, loader, targetRate, error);
}
} // namespace drums
