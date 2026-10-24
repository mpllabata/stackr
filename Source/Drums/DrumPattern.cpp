#include "DrumPattern.h"

#include <algorithm>
#include <cmath>

namespace drums
{
const char* feelName (unsigned bit)
{
    switch (bit)
    {
        case FeelStraight: return "straight";
        case FeelShuffle:  return "shuffle";
        case FeelSwing:    return "swing";
        case FeelHalfTime: return "half-time";
        default:           return "";
    }
}

unsigned feelFromName (const juce::String& n)
{
    for (unsigned bit : { (unsigned) FeelStraight, (unsigned) FeelShuffle, (unsigned) FeelSwing, (unsigned) FeelHalfTime })
        if (n.trim().equalsIgnoreCase (feelName (bit)))
            return bit;
    return 0;
}

juce::String feelText (unsigned mask)
{
    juce::StringArray a;
    for (unsigned bit : { (unsigned) FeelStraight, (unsigned) FeelShuffle, (unsigned) FeelSwing, (unsigned) FeelHalfTime })
        if ((mask & bit) != 0)
            a.add (feelName (bit));
    return a.joinIntoString (" + ");
}

namespace
{
    bool isNumber (const juce::var& v) { return v.isInt() || v.isInt64() || v.isDouble(); }

    bool readInt (const juce::var& v, int& out)
    {
        if (! isNumber (v))
            return false;
        const double d = (double) v;
        if (! std::isfinite (d) || d < -1.0e9 || d > 1.0e9)
            return false;
        out = (int) std::lround (d);
        return true;
    }

    /** Distributes [tick, note, velocity] triples over `numBars` bars of `barTicks`. */
    bool readEvents (const juce::var& arr, int numBars, int barTicks, Pattern& out)
    {
        const auto* a = arr.getArray();
        if (a == nullptr)
            return false;
        out.bars.assign ((size_t) numBars, {});
        out.pickups.clear();
        const int total = numBars * barTicks;
        for (const auto& e : *a)
        {
            const auto* t = e.getArray();
            if (t == nullptr || t->size() < 3)
                continue;
            int tick, note, vel;
            if (! readInt (t->getReference (0), tick) || ! readInt (t->getReference (1), note)
                || ! readInt (t->getReference (2), vel))
                continue;
            if (note < 0 || note > 127 || vel <= 0)
                continue;
            if (tick < 0 && tick >= -PPQ / 2 && (int) out.pickups.size() < MAX_EVENTS_PER_BAR)
            {
                Event pe;
                pe.tick = tick;
                pe.note = (uint8_t) note;
                pe.velocity = (uint8_t) std::min (vel, 127);
                out.pickups.push_back (pe);
            }
            tick = ((tick % total) + total) % total;           // wrap anything out of range
            auto& bar = out.bars[(size_t) (tick / barTicks)];
            if ((int) bar.size() >= MAX_EVENTS_PER_BAR)
                continue;
            Event ev;
            ev.tick = tick % barTicks;
            ev.note = (uint8_t) note;
            ev.velocity = (uint8_t) std::min (vel, 127);
            bar.push_back (ev);
        }
        for (auto& bar : out.bars)
            std::stable_sort (bar.begin(), bar.end(), [] (const Event& x, const Event& y) { return x.tick < y.tick; });
        return true;
    }

    bool fail (juce::String* error, const char* msg)
    {
        if (error != nullptr)
            *error = msg;
        return false;
    }
}

bool parseGroove (const juce::String& json, Groove& out, juce::String* error)
{
    juce::var root;
    if (juce::JSON::parse (json, root).failed() || ! root.isObject())
        return fail (error, "not a JSON object");
    if (root["format"].toString() != "stackr-groove")
        return fail (error, "not a groove file");
    int version = 0;
    if (! readInt (root["version"], version) || version < 1 || version > FORMAT_VERSION)
        return fail (error, "unsupported groove version");

    Groove g;
    g.id = root["id"].toString().trim();
    if (g.id.isEmpty() || g.id.length() > 64 || g.id.containsAnyOf ("/\\:"))
        return fail (error, "bad id");
    g.name = root["name"].toString().trim();
    if (g.name.isEmpty())
        g.name = g.id;
    g.genre = root["genre"].toString();
    g.drummer = root["source"]["drummer"].toString();

    int bpm = 120, bpb = 4, ppq = PPQ, bars = 0;
    if (root.hasProperty ("bpm") && ! readInt (root["bpm"], bpm))
        return fail (error, "bad bpm");
    g.bpm = juce::jlimit (40, 240, bpm);
    if (! readInt (root["beatsPerBar"], bpb) || bpb < 2 || bpb > 7)
        return fail (error, "bad beatsPerBar");
    g.beatsPerBar = bpb;
    if (root.hasProperty ("ppq") && (! readInt (root["ppq"], ppq) || ppq != PPQ))
        return fail (error, "unsupported ppq");
    if (! readInt (root["bars"], bars) || bars < 1 || bars > MAX_BARS)
        return fail (error, "bad bars");

    // compound meter: beatsPerBar counts dotted-quarter beats
    g.compound = root["compound"].isBool() && (bool) root["compound"];
    g.style = root["style"].toString();
    g.authored = root["source"]["authored"].isBool() && (bool) root["source"]["authored"];

    // feel tags (array of names; missing = straight), tempo range (clamped, ordered, contains bpm)
    g.feel = 0;
    if (const auto* fa = root["feel"].getArray())
        for (const auto& f : *fa)
            g.feel |= feelFromName (f.toString());
    if (g.feel == 0)
        g.feel = FeelStraight;
    int lo = 0, hi = 0;
    g.bpmMin = readInt (root["bpmMin"], lo) ? juce::jlimit (40, 240, lo) : 40;
    g.bpmMax = readInt (root["bpmMax"], hi) ? juce::jlimit (40, 240, hi) : 240;
    if (g.bpmMin > g.bpmMax)
        std::swap (g.bpmMin, g.bpmMax);
    g.bpmMin = std::min (g.bpmMin, g.bpm);
    g.bpmMax = std::max (g.bpmMax, g.bpm);

    // The bar length depends on the (compound) beat: re-read the beat events now that it is known.
    if (! readEvents (root["events"], bars, g.barTicks(), g.beat) || g.beat.numEvents() == 0)
        return fail (error, "no events");

    // optional variation: same bar count as the beat, played on alternate passes
    const auto& var = root["variation"];
    if (var.isObject())
    {
        Pattern v;
        int vb = 0;
        if (readInt (var["bars"], vb) && vb == bars && readEvents (var["events"], bars, g.barTicks(), v) && v.numEvents() > 0)
        {
            g.variation = std::move (v);
            g.hasVariation = true;
        }
    }

    // fills: "fills": [{bars:1, events}, ...] (new) or a single "fill" (older files); each exactly one bar
    std::vector<Pattern> fills;
    auto addFill = [&] (const juce::var& f)
    {
        Pattern p;
        if (f.isObject() && readEvents (f["events"], 1, g.barTicks(), p) && p.numEvents() > 0 && fills.size() < 8)
            fills.push_back (std::move (p));
    };
    if (const auto* fa = root["fills"].getArray())
        for (const auto& f : *fa)
            addFill (f);
    if (fills.empty())
        addFill (root["fill"]);
    if (! fills.empty())
    {
        g.hasFill = true;
        g.fill = std::move (fills.front());
        for (size_t i = 1; i < fills.size(); ++i)
            g.extraFills.push_back (std::move (fills[i]));
    }
    out = std::move (g);
    return true;
}

bool parseIndex (const juce::String& json, std::vector<GrooveInfo>& out, juce::String* error)
{
    juce::var root;
    if (juce::JSON::parse (json, root).failed() || ! root.isObject() || root["format"].toString() != "stackr-groove-index")
        return fail (error, "not a groove index");
    const auto* arr = root["grooves"].getArray();
    if (arr == nullptr)
        return fail (error, "no grooves");
    std::vector<GrooveInfo> rows;
    for (const auto& r : *arr)
    {
        if (! r.isObject())
            continue;
        GrooveInfo gi;
        gi.id = r["id"].toString();
        gi.file = r["file"].toString();
        if (gi.id.isEmpty() || gi.file.isEmpty() || gi.file.containsAnyOf ("/\\:") || gi.file.startsWith ("."))
            continue;
        gi.name = r["name"].toString().isNotEmpty() ? r["name"].toString() : gi.id;
        gi.genre = r["genre"].toString();
        gi.genreName = r["genreName"].toString().isNotEmpty() ? r["genreName"].toString() : gi.genre;
        gi.drummer = r["drummer"].toString();
        gi.style = r["style"].toString();
        gi.compound = r["compound"].isBool() && (bool) r["compound"];
        gi.authored = r["authored"].isBool() && (bool) r["authored"];
        gi.hasVariation = r["hasVariation"].isBool() && (bool) r["hasVariation"];
        gi.feel = 0;
        if (const auto* fa = r["feel"].getArray())
            for (const auto& f : *fa)
                gi.feel |= feelFromName (f.toString());
        if (gi.feel == 0)
            gi.feel = FeelStraight;
        int v = 0;
        gi.bpm = readInt (r["bpm"], v) ? juce::jlimit (40, 240, v) : 120;
        gi.beatsPerBar = readInt (r["beatsPerBar"], v) ? juce::jlimit (2, 7, v) : 4;
        gi.bars = readInt (r["bars"], v) ? juce::jlimit (1, MAX_BARS, v) : 2;
        gi.hasFill = r["hasFill"].isBool() && (bool) r["hasFill"];
        gi.numFills = readInt (r["numFills"], v) ? juce::jlimit (0, 8, v) : (gi.hasFill ? 1 : 0);
        gi.bpmMin = readInt (r["bpmMin"], v) ? juce::jlimit (40, 240, v) : 40;
        gi.bpmMax = readInt (r["bpmMax"], v) ? juce::jlimit (40, 240, v) : 240;
        if (gi.bpmMin > gi.bpmMax)
            std::swap (gi.bpmMin, gi.bpmMax);
        gi.bpmMin = std::min (gi.bpmMin, gi.bpm);
        gi.bpmMax = std::max (gi.bpmMax, gi.bpm);
        rows.push_back (std::move (gi));
    }
    out = std::move (rows);
    return true;
}
} // namespace drums
