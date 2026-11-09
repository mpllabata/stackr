#include "DrumSettings.h"

#include <cmath>

namespace drums
{
const char* startModeToString (StartMode m)
{
    switch (m)
    {
        case StartMode::AfterCountIn:  return "countin";
        case StartMode::WithFirstLoop: return "first";
        case StartMode::OnPedal:       return "pedal";
    }
    return "countin";
}

StartMode startModeFromString (const juce::String& s, StartMode fallback)
{
    if (s == "countin") return StartMode::AfterCountIn;
    if (s == "first")   return StartMode::WithFirstLoop;
    if (s == "pedal")   return StartMode::OnPedal;
    return fallback;
}

int sanitiseFillEvery (int n) noexcept { return (n == 4 || n == 8) ? n : 0; }

juce::var DrumSettings::toVar() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("grooveId", grooveId);
    o->setProperty ("start", startModeToString (start));
    o->setProperty ("fillEvery", fillEvery);
    o->setProperty ("level", (double) level);
    if (kitId.isNotEmpty())
        o->setProperty ("kit", kitId);
    o->setProperty ("countInOnly", countInOnly);
    if (room >= 0.0f)  o->setProperty ("room", (double) room);
    if (punch >= 0.0f) o->setProperty ("punch", (double) punch);
    if (tone >= 0.0f)  o->setProperty ("tone", (double) tone);
    o->setProperty ("humanise", (double) humanise);
    return juce::var (o);
}

bool DrumSettings::fromVar (const juce::var& v, DrumSettings& out)
{
    if (! v.isObject())
        return false;
    DrumSettings s;
    const auto id = v["grooveId"];
    if (id.isString())
    {
        const auto t = id.toString().trim();
        if (t.length() <= 64 && ! t.containsAnyOf ("/\\:"))
            s.grooveId = t;
    }
    s.start = startModeFromString (v["start"].toString());
    const auto fe = v["fillEvery"];
    s.fillEvery = (fe.isInt() || fe.isInt64() || fe.isDouble()) ? sanitiseFillEvery ((int) fe) : 0;
    const auto lv = v["level"];
    if (lv.isInt() || lv.isInt64() || lv.isDouble())
    {
        const double d = (double) lv;
        s.level = std::isfinite (d) ? (float) juce::jlimit (0.0, 1.0, d) : 0.7f;
    }
    const auto kit = v["kit"];
    if (kit.isString() && kit.toString().length() <= 64 && ! kit.toString().containsAnyOf ("/\\:"))
        s.kitId = kit.toString();
    s.countInOnly = v["countInOnly"].isBool() && (bool) v["countInOnly"];
    auto unitField = [&v] (const char* key, float fallback)
    {
        const auto f = v[juce::Identifier (key)];
        if (f.isInt() || f.isInt64() || f.isDouble())
        {
            const double d = (double) f;
            if (std::isfinite (d))
                return (float) juce::jlimit (0.0, 1.0, d);
        }
        return fallback;
    };
    s.room = unitField ("room", -1.0f);
    s.punch = unitField ("punch", -1.0f);
    s.tone = unitField ("tone", -1.0f);
    s.humanise = unitField ("humanise", 0.3f);
    out = s;
    return true;
}
} // namespace drums
