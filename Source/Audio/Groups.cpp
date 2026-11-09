#include "Groups.h"

#include <juce_core/juce_core.h>

namespace groups
{
namespace
{
const char* modeName (Mode m)
{
    switch (m) { case Mode::Free: return "free"; case Mode::Exclusive: return "exclusive"; case Mode::Step: return "step"; }
    return "free";
}
const char* timingName (Timing t)
{
    switch (t) { case Timing::Immediate: return "immediate"; case Timing::LoopEnd: return "loopEnd"; case Timing::NextBar: return "nextBar"; }
    return "loopEnd";
}
const char* outgoingName (Outgoing o)
{
    switch (o) { case Outgoing::Cut: return "cut"; case Outgoing::FadeOut: return "fadeOut"; case Outgoing::LetFinish: return "letFinish"; }
    return "cut";
}
const char* incomingName (Incoming i) { return i == Incoming::FadeIn ? "fadeIn" : "startNow"; }
const char* afterName (AfterRepeats a)
{
    switch (a) { case AfterRepeats::KeepLooping: return "keep"; case AfterRepeats::NextStep: return "nextStep"; case AfterRepeats::BackToFirst: return "backToFirst"; }
    return "keep";
}
const char* endName (EndOfList e)
{
    switch (e) { case EndOfList::StartOver: return "startOver"; case EndOfList::Stop: return "stop"; case EndOfList::KeepLast: return "keepLast"; }
    return "startOver";
}

template <class E>
bool parseEnum (const juce::var& v, const char* const* names, int count, E& out, E fallback)
{
    if (v.isVoid()) { out = fallback; return true; }
    if (! v.isString()) return false;
    const auto s = v.toString();
    for (int i = 0; i < count; ++i)
        if (s == names[i]) { out = (E) i; return true; }
    return false;
}

const char* const kModes[]    = { "free", "exclusive", "step" };
const char* const kTimings[]  = { "immediate", "loopEnd", "nextBar" };
const char* const kOutgoing[] = { "cut", "fadeOut", "letFinish" };
const char* const kIncoming[] = { "startNow", "fadeIn" };
const char* const kAfter[]    = { "keep", "nextStep", "backToFirst" };
const char* const kAdvance[]  = { "manual", "auto" };
const char* const kEnd[]      = { "startOver", "stop", "keepLast" };

int nearestFadeIdx (int ms)
{
    int best = 0;
    for (int i = 1; i < NUM_FADES; ++i)
        if (std::abs (FADE_MS[i] - ms) < std::abs (FADE_MS[best] - ms))
            best = i;
    return best;
}

std::string clampName (const juce::String& s)
{
    return s.trim().substring (0, 24).toStdString();
}

// ---- legacy M4 {"sections":[{"tracks":[..],"mode":"switching|free","tailMs":30}]}
bool fromLegacy (const juce::var& root, GroupsConfig& out)
{
    const auto* arr = root["sections"].getArray();
    if (arr == nullptr || arr->isEmpty() || arr->size() > MAX_GROUPS)
        return false;

    GroupsConfig c;
    int next = 0;
    int maxTail = 0;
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
            if (t != next || t >= MAX_TRACKS)
                return false;
            c.groupOf[(size_t) t] = s;
            ++next;
        }
        const auto modeStr = item["mode"].toString();
        if (modeStr == "free")           c.g[(size_t) s].mode = Mode::Free;
        else if (modeStr == "switching") c.g[(size_t) s].mode = Mode::Exclusive;
        else return false;
        if (c.g[(size_t) s].mode == Mode::Exclusive && item.hasProperty ("tailMs"))
            maxTail = std::max (maxTail, (int) item["tailMs"]);
    }
    if (next != MAX_TRACKS)
        return false;

    if (arr->size() == 1)                       // a lone switching section is just an ordinary looper
        c.g[0].mode = Mode::Free;

    if (maxTail > 50)                           // 30 ms was the old de-click default; longer = a real fade-out
    {
        c.fadeIdx = nearestFadeIdx (maxTail);
        for (int s = 0; s < arr->size(); ++s)
            if (c.g[(size_t) s].mode == Mode::Exclusive)
                c.g[(size_t) s].outgoing = Outgoing::FadeOut;
    }
    out = c;
    return true;
}
} // namespace

//==============================================================================
std::string GroupsConfig::toJson() const
{
    juce::Array<juce::var> list;
    for (int i = 0; i < MAX_GROUPS; ++i)
    {
        auto* o = new juce::DynamicObject();
        juce::Array<juce::var> tracks;
        for (int t = 0; t < MAX_TRACKS; ++t)
            if (groupOf[(size_t) t] == i)
                tracks.add (t);
        const auto& s = g[(size_t) i];
        o->setProperty ("name", juce::String (names[(size_t) i]));
        o->setProperty ("tracks", tracks);
        o->setProperty ("mode", modeName (s.mode));
        o->setProperty ("timing", timingName (s.timing));
        o->setProperty ("outgoing", outgoingName (s.outgoing));
        o->setProperty ("incoming", incomingName (s.incoming));
        o->setProperty ("repeats", REPEAT_VALUES[std::clamp (s.repeats, 0, NUM_REPEATS - 1)]);
        o->setProperty ("afterRepeats", afterName (s.after));
        o->setProperty ("instantRecord", s.instantRecord);
        list.add (juce::var (o));
    }
    auto* seq = new juce::DynamicObject();
    seq->setProperty ("advance", advance == Advance::Auto ? "auto" : "manual");
    seq->setProperty ("endOfList", endName (endOfList));

    auto* root = new juce::DynamicObject();
    root->setProperty ("version", 2);
    root->setProperty ("groups", list);
    root->setProperty ("sequence", juce::var (seq));
    root->setProperty ("fadeMs", FADE_MS[std::clamp (fadeIdx, 0, NUM_FADES - 1)]);
    return juce::JSON::toString (juce::var (root), true).toStdString();
}

bool GroupsConfig::isLegacySectionsJson (const std::string& text)
{
    const auto root = juce::JSON::parse (juce::String (text));
    return root.isObject() && root["sections"].isArray() && ! root["groups"].isArray();
}

bool GroupsConfig::fromJson (const std::string& text, GroupsConfig& out)
{
    const auto root = juce::JSON::parse (juce::String (text));
    if (! root.isObject())
        return false;
    if (! root["groups"].isArray())
        return fromLegacy (root, out);

    const auto* arr = root["groups"].getArray();
    if (arr->isEmpty() || arr->size() > MAX_GROUPS)
        return false;

    GroupsConfig c;
    std::array<bool, MAX_TRACKS> seen {};
    for (int i = 0; i < arr->size(); ++i)
    {
        const auto& item = arr->getReference (i);
        if (! item.isObject())
            return false;
        const auto* tracks = item["tracks"].getArray();
        if (tracks == nullptr)
            return false;
        for (const auto& tv : *tracks)
        {
            if (! (tv.isInt() || tv.isInt64()))
                return false;
            const int t = (int) tv;
            if (t < 0 || t >= MAX_TRACKS || seen[(size_t) t])
                return false;
            seen[(size_t) t] = true;
            c.groupOf[(size_t) t] = i;
        }

        auto& s = c.g[(size_t) i];
        if (! parseEnum (item["mode"], kModes, 3, s.mode, Mode::Free)
            || ! parseEnum (item["timing"], kTimings, 3, s.timing, Timing::LoopEnd)
            || ! parseEnum (item["outgoing"], kOutgoing, 3, s.outgoing, Outgoing::Cut)
            || ! parseEnum (item["incoming"], kIncoming, 2, s.incoming, Incoming::StartNow)
            || ! parseEnum (item["afterRepeats"], kAfter, 3, s.after, AfterRepeats::KeepLooping))
            return false;

        if (item.hasProperty ("instantRecord"))
        {
            if (! item["instantRecord"].isBool())
                return false;
            s.instantRecord = (bool) item["instantRecord"];
        }

        if (item.hasProperty ("repeats"))
        {
            const auto& rv = item["repeats"];
            if (! (rv.isInt() || rv.isInt64()))
                return false;
            const int r = (int) rv;
            int idx = -1;
            for (int k = 0; k < NUM_REPEATS; ++k)
                if (REPEAT_VALUES[k] == r) idx = k;
            if (idx < 0)
                return false;
            s.repeats = idx;
        }
        if (item.hasProperty ("name"))
        {
            if (! item["name"].isString())
                return false;
            c.names[(size_t) i] = clampName (item["name"].toString());
        }
    }
    for (bool b : seen)
        if (! b)
            return false;

    const auto& seq = root["sequence"];
    if (seq.isObject())
    {
        if (! parseEnum (seq["advance"], kAdvance, 2, c.advance, Advance::Manual)
            || ! parseEnum (seq["endOfList"], kEnd, 3, c.endOfList, EndOfList::StartOver))
            return false;
    }
    if (root.hasProperty ("fadeMs"))
    {
        if (! (root["fadeMs"].isInt() || root["fadeMs"].isInt64()))
            return false;
        c.fadeIdx = nearestFadeIdx ((int) root["fadeMs"]);
    }
    out = c;
    return true;
}

//==============================================================================
GroupsConfig GroupsConfig::presetAllFree()
{
    return {};
}

GroupsConfig GroupsConfig::presetVerseChorus()
{
    GroupsConfig c;
    c.groupOf = { 0, 0, 1, 1 };
    for (int i = 0; i < 2; ++i)
    {
        c.g[(size_t) i].mode = Mode::Exclusive;
        c.g[(size_t) i].timing = Timing::LoopEnd;
        c.g[(size_t) i].outgoing = Outgoing::LetFinish;
    }
    c.names[0] = "Verse";
    c.names[1] = "Chorus";
    return c;
}

GroupsConfig GroupsConfig::presetSongInSteps()
{
    GroupsConfig c;
    c.groupOf = { 0, 1, 2, 3 };
    for (int i = 0; i < MAX_GROUPS; ++i)
    {
        auto& s = c.g[(size_t) i];
        s.mode = Mode::Step;
        s.timing = Timing::LoopEnd;
        s.outgoing = Outgoing::LetFinish;
        s.repeats = 2;                      // 4 repeats
        s.after = AfterRepeats::NextStep;
    }
    c.advance = Advance::Auto;
    c.endOfList = EndOfList::Stop;
    return c;
}

//==============================================================================
std::string describeGroup (const GroupsConfig& c, int group)
{
    group = std::clamp (group, 0, MAX_GROUPS - 1);
    const auto& s = c.g[(size_t) group];
    std::string name = c.displayName (group);

    std::string tracks;
    int n = 0;
    for (int t = 0; t < MAX_TRACKS; ++t)
        if (c.groupOf[(size_t) t] == group)
            tracks += (n++ ? ", " : "") + std::to_string (t + 1);
    if (n == 0)
        return name + " has no tracks. Drag a track onto it, or use a track's menu: Move to group.";

    std::string out = name + " (track" + (n > 1 ? "s " : " ") + tracks + "): ";
    if (s.mode == Mode::Free)
        return out + "Free. Its tracks play on their own and are never stopped or started by other groups.";

    const std::string fade = c.fadeIdx == 0 ? std::string ("one beat (250 ms without a tempo grid)")
                                            : std::to_string (FADE_MS[std::clamp (c.fadeIdx, 0, NUM_FADES - 1)]) + " ms";
    out += s.mode == Mode::Exclusive ? "Exclusive. Only one exclusive or step group sounds at a time." : "Step. Part of the step sequence, one step at a time.";

    out += " Pressing one of its tracks while another group plays queues it (NEXT); it takes over ";
    switch (s.timing)
    {
        case Timing::Immediate: out += "right away"; break;
        case Timing::LoopEnd:   out += "at the end of the playing group's loop"; break;
        case Timing::NextBar:   out += "on the next bar (at the end of the loop if there is no tempo grid)"; break;
    }
    out += ". ";
    out += s.instantRecord ? "Record on one of its empty tracks switches at once (the old group stops with a 10 ms fade)"
                           : "Record on one of its empty tracks follows the same timing";
    out += ". When it is left, it ";
    switch (s.outgoing)
    {
        case Outgoing::Cut:       out += "stops with a quick 30 ms fade"; break;
        case Outgoing::FadeOut:   out += "fades out over " + fade; break;
        case Outgoing::LetFinish: out += "plays on to the end of each track's own loop, then stops"; break;
    }
    out += "; when it starts, it ";
    out += s.incoming == Incoming::FadeIn ? "fades in over " + fade : std::string ("starts at once");
    out += ". Pressing a queued group again cancels it; a quick double-tap on the pedal switches immediately.";

    if (s.mode == Mode::Step)
    {
        const int step = c.stepIndex (group) + 1;
        out += " It is step " + std::to_string (step) + " of " + std::to_string (std::max (c.numSteps(), 1)) + ".";
        const int rep = c.repeatCount (group);
        if (c.advance == Advance::Manual)
            out += " The sequence only moves on when you press next step / a track of another group.";
        else if (rep == 0 || s.after == AfterRepeats::KeepLooping)
            out += " It keeps looping until you move on.";
        else
        {
            out += " After " + std::to_string (rep) + (rep == 1 ? " loop" : " loops") + " of its longest track it ";
            out += s.after == AfterRepeats::NextStep ? "moves to the next step" : "goes back to the first step";
            out += "; pressing a pedal during the count wins and restarts the count.";
        }
        {
            out += " After the last step: ";
            switch (c.endOfList)
            {
                case EndOfList::StartOver: out += "start over at the first step."; break;
                case EndOfList::Stop:      out += "stop."; break;
                case EndOfList::KeepLast:  out += "keep looping the last step."; break;
            }
        }
    }
    return out;
}
} // namespace groups
