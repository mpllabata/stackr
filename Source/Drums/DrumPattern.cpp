#include "DrumPattern.h"

#include <algorithm>
#include <cmath>

namespace drums
{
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

    if (! readEvents (root["events"], bars, g.barTicks(), g.beat) || g.beat.numEvents() == 0)
        return fail (error, "no events");

    const auto& fill = root["fill"];
    if (fill.isObject())
    {
        Pattern f;
        if (readEvents (fill["events"], 1, g.barTicks(), f) && f.numEvents() > 0)
        {
            g.fill = std::move (f);
            g.hasFill = true;
        }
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
        int v = 0;
        gi.bpm = readInt (r["bpm"], v) ? juce::jlimit (40, 240, v) : 120;
        gi.beatsPerBar = readInt (r["beatsPerBar"], v) ? juce::jlimit (2, 7, v) : 4;
        gi.bars = readInt (r["bars"], v) ? juce::jlimit (1, MAX_BARS, v) : 2;
        gi.hasFill = r["hasFill"].isBool() && (bool) r["hasFill"];
        rows.push_back (std::move (gi));
    }
    out = std::move (rows);
    return true;
}
} // namespace drums
