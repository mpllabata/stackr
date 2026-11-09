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

namespace
{
    constexpr int kMaxStateChars = 24 * 1024 * 1024;   // base64 of a ~18 MB plugin state; larger is refused
}

juce::var InstrumentSettings::toVar() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("use", use);
    if (pluginXml.isNotEmpty())
        o->setProperty ("plugin", pluginXml);
    if (stateBase64.isNotEmpty())
        o->setProperty ("state", stateBase64);
    o->setProperty ("map", map.id);
    if (map.id == "custom")
    {
        juce::Array<juce::var> a;
        for (int n : map.custom)
            a.add (n);
        o->setProperty ("notes", a);
    }
    return juce::var (o);
}

bool InstrumentSettings::fromVar (const juce::var& v, InstrumentSettings& out)
{
    if (! v.isObject())
        return false;
    InstrumentSettings s;
    s.use = v["use"].isBool() && (bool) v["use"];
    const auto p = v["plugin"];
    if (p.isString() && p.toString().length() < 65536)
        s.pluginXml = p.toString();
    const auto st = v["state"];
    if (st.isString() && st.toString().length() < kMaxStateChars)
        s.stateBase64 = st.toString();
    const auto id = v["map"].toString();
    if (id == "custom")
    {
        const auto* arr = v["notes"].getArray();
        if (arr != nullptr && arr->size() == kNumRoles)
        {
            s.map.id = "custom";
            for (int i = 0; i < kNumRoles; ++i)
            {
                const auto& e = (*arr)[i];
                s.map.custom[(size_t) i] = (e.isInt() || e.isInt64() || e.isDouble()) ? juce::jlimit (-1, 127, (int) e) : -1;
            }
        }
    }
    else if (findNoteMapPreset (id) != nullptr)
        s.map.id = id;
    if (! s.hasPlugin())
        s.use = false;      // nothing to play through
    out = s;
    return true;
}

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
    if (busBypass)
        o->setProperty ("busBypass", true);
    if (instrument.hasPlugin() || instrument.use)
        o->setProperty ("instrument", instrument.toVar());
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
    s.busBypass = v["busBypass"].isBool() && (bool) v["busBypass"];
    InstrumentSettings::fromVar (v["instrument"], s.instrument);
    out = s;
    return true;
}
} // namespace drums
