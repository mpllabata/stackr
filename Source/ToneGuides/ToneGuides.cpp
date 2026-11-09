#include "ToneGuides.h"

#ifdef STACKR_HAS_TONEGUIDE_DATA
 #include "StackrToneGuideData.h"
#endif

namespace toneguides
{
namespace
{
juce::String str (const juce::var& v) { return v.isString() ? v.toString().trim() : juce::String(); }

juce::StringArray strings (const juce::var& v, bool lower)
{
    juce::StringArray out;
    if (auto* a = v.getArray())
        for (auto& e : *a)
            if (e.isString() && e.toString().trim().isNotEmpty())
                out.add (lower ? e.toString().trim().toLowerCase() : e.toString().trim());
    return out;
}
} // namespace

juce::String Guide::toneName() const
{
    return (artist + juce::String::fromUTF8 (" \xE2\x80\x93 ") + sound).substring (0, 60);
}

bool Guide::matches (const juce::String& needle) const
{
    const auto n = needle.trim();
    if (n.isEmpty())
        return true;
    if (artist.containsIgnoreCase (n) || sound.containsIgnoreCase (n) || songs.containsIgnoreCase (n)
        || era.containsIgnoreCase (n) || tags.joinIntoString (" ").containsIgnoreCase (n))
        return true;
    for (const auto& b : chain)
        if (b.component.containsIgnoreCase (n))
            return true;
    return false;
}

bool isAmpComponent (const juce::String& name)
{
    static const char* amps[] = { "AC Box", "AC BOX XV", "Bass Invader", "Bass Pro", "Bass Rage", "Chicago", "Citrus", "Cool Plex",
                                  "Fire Breather", "Fire Seeker", "Gratifier", "High White", "Hot Plex", "Hot Solo+", "Jazz Amp",
                                  "Jump", "Lead 800", "Plex", "Rammfire", "Reverb Delight", "Super Fast 100", "Twang Reverb",
                                  "Tweed Delight", "Tweedman", "Ultrasonic", "Van 51" };
    for (auto* a : amps)
        if (name.equalsIgnoreCase (a))
            return true;
    return false;
}

bool isPreAmpComponent (const juce::String& name)
{
    for (auto* k : { "Wah", "Fuzz", "Skreamer", "Booster", "Distortion", "Compressor" })
        if (name.containsIgnoreCase (k))
            return true;
    return name.equalsIgnoreCase ("Cat");
}

std::vector<Guide> parse (const juce::String& jsonText, juce::StringArray* problems)
{
    std::vector<Guide> out;
    juce::var root;
    if (jsonText.trim().isEmpty() || juce::JSON::parse (jsonText, root).failed())
    {
        if (problems != nullptr)
            problems->add ("not valid JSON");
        return out;
    }

    // Accept {"guides":[...]} or a bare array.
    juce::var list = root.isArray() ? root : (root.isObject() ? root.getProperty ("guides", juce::var()) : juce::var());
    auto* arr = list.getArray();
    if (arr == nullptr)
    {
        if (problems != nullptr)
            problems->add ("no guides array");
        return out;
    }

    int index = 0;
    for (auto& e : *arr)
    {
        ++index;
        if (! e.isObject())
        {
            if (problems != nullptr)
                problems->add ("entry " + juce::String (index) + " is not an object");
            continue;
        }

        Guide g;
        g.artist = str (e.getProperty ("artist", {}));
        g.sound = str (e.getProperty ("sound", {}));
        if (g.sound.isEmpty())
            g.sound = str (e.getProperty ("songs", {}));
        if (g.artist.isEmpty() || g.sound.isEmpty())
        {
            if (problems != nullptr)
                problems->add ("entry " + juce::String (index) + " has no artist/sound");
            continue;
        }

        g.id = str (e.getProperty ("id", {}));
        if (g.id.isEmpty())
            g.id = "guide-" + juce::String (index);
        g.songs = str (e.getProperty ("songs", {}));
        g.era = str (e.getProperty ("era", {}));
        g.tags = strings (e.getProperty ("tags", {}), true);
        g.suggested = (bool) e.getProperty ("suggested", false);
        g.originalGear = str (e.getProperty ("originalGear", {}));
        g.playingTips = str (e.getProperty ("playingTips", {}));
        g.guitarYouOwn = str (e.getProperty ("guitarYouOwn", {}));
        g.sources = strings (e.getProperty ("sources", {}), false);

        if (auto* chain = e.getProperty ("grChain", {}).getArray())
            for (auto& b : *chain)
            {
                ChainBlock cb;
                cb.component = str (b.getProperty ("component", {}));
                if (cb.component.isEmpty())
                    continue;
                cb.settings = str (b.getProperty ("settings", {}));
                cb.note = str (b.getProperty ("note", {}));
                g.chain.push_back (std::move (cb));
            }
        out.push_back (std::move (g));
    }
    return out;
}

juce::StringArray artistsOf (const std::vector<Guide>& guides)
{
    juce::StringArray out;
    for (const auto& g : guides)
        out.addIfNotAlreadyThere (g.artist);
    return out;
}

std::vector<Guide> loadBundled()
{
#ifdef STACKR_HAS_TONEGUIDE_DATA
    return parse (juce::String::fromUTF8 (StackrToneGuideData::guides_json, StackrToneGuideData::guides_jsonSize));
#else
    return {};
#endif
}

} // namespace toneguides
