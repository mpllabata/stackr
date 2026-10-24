#include "Sections.h"

#include <juce_core/juce_core.h>

namespace sections
{
std::string SectionLayout::toJson() const
{
    juce::Array<juce::var> list;
    for (int s = 0; s < count; ++s)
    {
        auto* o = new juce::DynamicObject();
        juce::Array<juce::var> tracks;
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (sectionOf[(size_t) t] == s)
                tracks.add (t);
        o->setProperty ("tracks", tracks);
        o->setProperty ("mode", mode[(size_t) s] == Mode::Free ? "free" : "switching");
        o->setProperty ("tailMs", tailMs (s));
        list.add (juce::var (o));
    }
    auto* root = new juce::DynamicObject();
    root->setProperty ("version", 1);
    root->setProperty ("sections", list);
    return juce::JSON::toString (juce::var (root), true).toStdString();
}

bool SectionLayout::fromJson (const std::string& text, SectionLayout& out)
{
    const auto root = juce::JSON::parse (juce::String (text));
    const auto* arr = root["sections"].getArray();
    if (arr == nullptr || arr->isEmpty() || arr->size() > MAX_SECTIONS)
        return false;

    SectionLayout l;
    std::array<bool, MAX_TRACKS> seen {};
    int next = 0;                         // contiguity: sections list tracks 0,1,2.. in order
    l.count = arr->size();

    for (int s = 0; s < arr->size(); ++s)
    {
        const auto& item = arr->getReference (s);
        const auto* tracks = item["tracks"].getArray();
        if (tracks == nullptr || tracks->isEmpty())
            return false;
        for (const auto& tv : *tracks)
        {
            if (! (tv.isInt() || tv.isInt64()))
                return false;
            const int t = (int) tv;
            if (t != next || t >= MAX_TRACKS || seen[(size_t) t])
                return false;
            seen[(size_t) t] = true;
            l.sectionOf[(size_t) t] = s;
            ++next;
        }

        const auto modeStr = item["mode"].toString();
        if (modeStr == "free")           l.mode[(size_t) s] = Mode::Free;
        else if (modeStr == "switching") l.mode[(size_t) s] = Mode::Switching;
        else return false;

        const auto ms = item.hasProperty ("tailMs") ? (int) item["tailMs"] : TAIL_MS[0];
        int best = 0;
        for (int i = 1; i < NUM_TAILS; ++i)
            if (std::abs (TAIL_MS[i] - ms) < std::abs (TAIL_MS[best] - ms))
                best = i;
        l.tail[(size_t) s] = best;
    }

    if (next != MAX_TRACKS || ! l.isValid())
        return false;
    out = l;
    return true;
}
} // namespace sections
