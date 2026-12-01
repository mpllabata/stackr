#include "PedalLayout.h"
#include "PedalConfig.h"

#include <algorithm>

#include <juce_core/juce_core.h>

//==============================================================================
// Actions

const char* actionIdToString (PedalActionId id)
{
    switch (id)
    {
        case PedalActionId::None:            return "none";
        case PedalActionId::TrackCycle:      return "track_cycle";
        case PedalActionId::TrackStop:       return "track_stop";
        case PedalActionId::TrackClear:      return "track_clear";
        case PedalActionId::Undo:            return "undo";
        case PedalActionId::Redo:            return "redo";
        case PedalActionId::StopAll:         return "stop_all";
        case PedalActionId::ResumeAll:       return "resume_all";
        case PedalActionId::SelectNextTrack: return "select_next_track";
        case PedalActionId::SelectPrevTrack: return "select_prev_track";
        case PedalActionId::NextTone:        return "next_tone";
        case PedalActionId::PrevTone:        return "prev_tone";
        case PedalActionId::FirstTone:       return "first_tone";
        case PedalActionId::NextSong:        return "next_song";
        case PedalActionId::PrevSong:        return "prev_song";
        case PedalActionId::SwitchGroup:     return "switch_group";
        case PedalActionId::NextStep:        return "next_step";
        case PedalActionId::PrevStep:        return "prev_step";
        case PedalActionId::DrumsStartStop:  return "drums_start_stop";
        case PedalActionId::DrumsFill:       return "drums_fill";
        case PedalActionId::TapTempo:        return "tap_tempo";
    }
    return "none";
}

PedalActionId actionIdFromString (const std::string& name)
{
    static const PedalActionId all[] = {
        PedalActionId::None, PedalActionId::TrackCycle, PedalActionId::TrackStop,
        PedalActionId::TrackClear, PedalActionId::Undo, PedalActionId::Redo,
        PedalActionId::StopAll, PedalActionId::ResumeAll, PedalActionId::SelectNextTrack,
        PedalActionId::SelectPrevTrack, PedalActionId::NextTone, PedalActionId::PrevTone,
        PedalActionId::FirstTone, PedalActionId::NextSong, PedalActionId::PrevSong, PedalActionId::SwitchGroup,
        PedalActionId::NextStep, PedalActionId::PrevStep, PedalActionId::DrumsStartStop, PedalActionId::DrumsFill, PedalActionId::TapTempo };

    // Layouts saved before M12 (sections) keep working: the old names map to the group actions.
    if (name == "switch_section") return PedalActionId::SwitchGroup;
    if (name == "next_section")   return PedalActionId::NextStep;

    for (auto id : all)
        if (name == actionIdToString (id))
            return id;
    return PedalActionId::None;
}

std::string actionLabel (const PedalActionRef& a)
{
    const auto trackSuffix = [&] { return " - Track " + std::to_string (a.track + 1); };
    switch (a.id)
    {
        case PedalActionId::None:            return "(nothing)";
        case PedalActionId::TrackCycle:      return "Rec / Play / Overdub" + trackSuffix();
        case PedalActionId::TrackStop:       return "Stop" + trackSuffix();
        case PedalActionId::TrackClear:      return "Clear" + trackSuffix();
        case PedalActionId::Undo:            return "Undo";
        case PedalActionId::Redo:            return "Redo";
        case PedalActionId::StopAll:         return "Stop all";
        case PedalActionId::ResumeAll:       return "Resume all";
        case PedalActionId::SelectNextTrack: return "Select next track";
        case PedalActionId::SelectPrevTrack: return "Select previous track";
        case PedalActionId::NextTone:        return "Next tone";
        case PedalActionId::PrevTone:        return "Previous tone";
        case PedalActionId::FirstTone:       return "First tone";
        case PedalActionId::NextSong:        return "Next song";
        case PedalActionId::PrevSong:        return "Previous song";
        case PedalActionId::SwitchGroup:     return std::string ("Switch to group ") + (char) ('A' + std::clamp (a.track, 0, 3));
        case PedalActionId::NextStep:        return "Next step";
        case PedalActionId::PrevStep:        return "Previous step";
        case PedalActionId::DrumsStartStop:  return "Drums start / stop";
        case PedalActionId::DrumsFill:       return "Drums fill (next bar)";
        case PedalActionId::TapTempo:        return "Tap tempo";
    }
    return "";
}

std::vector<PedalActionRef> actionCatalog (int numTracks)
{
    std::vector<PedalActionRef> out;
    out.push_back ({ PedalActionId::None, 0 });
    for (auto id : { PedalActionId::TrackCycle, PedalActionId::TrackStop, PedalActionId::TrackClear })
        for (int t = 0; t < numTracks; ++t)
            out.push_back ({ id, t });
    for (auto id : { PedalActionId::Undo, PedalActionId::Redo, PedalActionId::StopAll,
                     PedalActionId::ResumeAll, PedalActionId::SelectNextTrack,
                     PedalActionId::SelectPrevTrack })
        out.push_back ({ id, 0 });
    for (int s = 0; s < numTracks; ++s)      // at most one group per track
        out.push_back ({ PedalActionId::SwitchGroup, s });
    out.push_back ({ PedalActionId::NextStep, 0 });
    out.push_back ({ PedalActionId::PrevStep, 0 });
    for (auto id : { PedalActionId::NextTone, PedalActionId::PrevTone, PedalActionId::FirstTone,
                     PedalActionId::NextSong, PedalActionId::PrevSong,
                     PedalActionId::DrumsStartStop, PedalActionId::DrumsFill, PedalActionId::TapTempo })
        out.push_back ({ id, 0 });
    return out;
}

//==============================================================================
// Layout

static void applyDefaultActions (PedalButtonConfig& b, int index)
{
    const int track = index % PedalLayout::DEFAULT_TRACKS;
    b.tap       = { PedalActionId::TrackCycle, track };
    b.hold      = { PedalActionId::TrackClear, track };
    b.doubleTap = { PedalActionId::TrackStop,  track };
}

PedalLayout PedalLayout::makeDefault()
{
    PedalLayout l;
    for (int i = 0; i < PedalConfig::NUM_BUTTONS; ++i)
    {
        PedalButtonConfig b;
        b.bound = true;
        b.binding = { PedalMsgType::ControlChange, PedalConfig::CC_BASE + i, PedalConfig::MIDI_CHANNEL };
        b.behaviour = PedalBehaviour::Momentary;
        applyDefaultActions (b, i);
        l.buttons.push_back (b);
    }
    return l;
}

PedalLayout PedalLayout::makeUnbound()
{
    PedalLayout l;
    l.setNumButtons (DEFAULT_TRACKS);
    return l;
}

PedalLayout PedalLayout::initialFromSaved (const std::string& savedJson, bool legacyInstall)
{
    if (! savedJson.empty())
        if (auto saved = fromJson (savedJson))
            return *saved;
    return legacyInstall ? makeDefault() : makeUnbound();
}

bool PedalLayout::anyBound() const noexcept
{
    for (const auto& b : buttons)
        if (b.bound)
            return true;
    return false;
}

void PedalLayout::setNumButtons (int n)
{
    n = std::clamp (n, MIN_BUTTONS, MAX_BUTTONS);
    while ((int) buttons.size() > n)
        buttons.pop_back();
    while ((int) buttons.size() < n)
    {
        PedalButtonConfig b;   // unbound
        applyDefaultActions (b, (int) buttons.size());
        buttons.push_back (b);
    }
}

void PedalLayout::setLearned (int i, const PedalBinding& binding, PedalBehaviour behaviour)
{
    auto& b = button (i);
    b.bound = true;
    b.binding = binding;
    b.behaviour = (binding.type == PedalMsgType::ProgramChange) ? PedalBehaviour::SinglePerPress : behaviour;
    if (! b.supportsHold())
        b.hold = {};
}

int PedalLayout::findConflict (const PedalBinding& binding, int exceptButton) const
{
    for (int i = 0; i < numButtons(); ++i)
        if (i != exceptButton && buttons[(size_t) i].bound && buttons[(size_t) i].binding == binding)
            return i;
    return -1;
}

std::optional<PedalButtonEvent> PedalLayout::match (const PedalRawMessage& m) const
{
    for (int i = 0; i < numButtons(); ++i)
    {
        const auto& b = buttons[(size_t) i];
        if (! b.bound || b.binding.type != m.type || b.binding.number != m.number
            || b.binding.channel != m.channel)
            continue;

        if (b.behaviour == PedalBehaviour::Momentary)
            return PedalButtonEvent { i, m.value > 0, false };

        // Non-momentary: each message is a whole press. A note-off is not a press.
        if (m.type == PedalMsgType::Note && m.value == 0)
            return std::nullopt;
        return PedalButtonEvent { i, true, true };
    }
    return std::nullopt;
}

void PedalLayout::sanitise()
{
    setNumButtons ((int) buttons.size());
    for (auto& b : buttons)
    {
        b.binding.number  = std::clamp (b.binding.number, 0, 127);
        b.binding.channel = std::clamp (b.binding.channel, 1, 16);
        if (b.binding.type == PedalMsgType::ProgramChange)
            b.behaviour = PedalBehaviour::SinglePerPress;
        if (! b.supportsHold())
            b.hold = {};
        for (auto* a : { &b.tap, &b.hold, &b.doubleTap })
            if (a->takesIndex() && (a->track < 0 || a->track >= DEFAULT_TRACKS))
                *a = {};   // track no longer exists: drop the action
    }

    // A message may drive only one button: later duplicates become unbound.
    for (int i = 0; i < numButtons(); ++i)
        if (buttons[(size_t) i].bound && findConflict (buttons[(size_t) i].binding, i) >= 0
            && findConflict (buttons[(size_t) i].binding, i) < i)
            buttons[(size_t) i].bound = false;
}

bool PedalLayout::operator== (const PedalLayout& o) const
{
    if (buttons.size() != o.buttons.size())
        return false;
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        const auto& a = buttons[i];
        const auto& b = o.buttons[i];
        if (a.bound != b.bound || a.behaviour != b.behaviour || a.tap != b.tap
            || a.hold != b.hold || a.doubleTap != b.doubleTap)
            return false;
        if (a.bound && a.binding != b.binding)
            return false;
    }
    return true;
}

std::string PedalLayout::describeBehaviour (PedalBehaviour b)
{
    switch (b)
    {
        case PedalBehaviour::Momentary:      return "momentary";
        case PedalBehaviour::SinglePerPress: return "single press";
        case PedalBehaviour::LatchingToggle: return "latching";
    }
    return "";
}

std::string PedalLayout::describeBinding (const PedalButtonConfig& b)
{
    if (! b.bound)
        return "not learned";
    const char* kind = b.binding.type == PedalMsgType::ControlChange ? "CC"
                     : b.binding.type == PedalMsgType::Note ? "Note" : "PC";
    return std::string (kind) + " " + std::to_string (b.binding.number)
         + " - ch " + std::to_string (b.binding.channel) + " - " + describeBehaviour (b.behaviour);
}

//==============================================================================
// JSON

static const char* typeToString (PedalMsgType t)
{
    return t == PedalMsgType::ControlChange ? "cc" : t == PedalMsgType::Note ? "note" : "pc";
}

static const char* behaviourToString (PedalBehaviour b)
{
    return b == PedalBehaviour::Momentary ? "momentary"
         : b == PedalBehaviour::SinglePerPress ? "single" : "latching";
}

static juce::var actionToVar (const PedalActionRef& a)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("id", juce::String (actionIdToString (a.id)));
    if (a.takesIndex())
        o->setProperty ("track", a.track);
    return juce::var (o);
}

static PedalActionRef actionFromVar (const juce::var& v)
{
    PedalActionRef a;
    a.id = actionIdFromString (v["id"].toString().toStdString());
    a.track = (int) v.getProperty ("track", 0);
    return a;
}

std::string PedalLayout::toJson() const
{
    juce::Array<juce::var> list;
    for (const auto& b : buttons)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("bound", b.bound);
        o->setProperty ("type", juce::String (typeToString (b.binding.type)));
        o->setProperty ("number", b.binding.number);
        o->setProperty ("channel", b.binding.channel);
        o->setProperty ("behaviour", juce::String (behaviourToString (b.behaviour)));
        o->setProperty ("tap", actionToVar (b.tap));
        o->setProperty ("hold", actionToVar (b.hold));
        o->setProperty ("doubleTap", actionToVar (b.doubleTap));
        list.add (juce::var (o));
    }

    auto* root = new juce::DynamicObject();
    root->setProperty ("version", 1);
    root->setProperty ("buttons", list);
    return juce::JSON::toString (juce::var (root), true).toStdString();
}

std::optional<PedalLayout> PedalLayout::fromJson (const std::string& json)
{
    const auto root = juce::JSON::parse (juce::String (json));
    if (! root.isObject())
        return std::nullopt;

    if ((int) root.getProperty ("version", 0) != 1)
        return std::nullopt;

    const auto* list = root["buttons"].getArray();
    if (list == nullptr || list->isEmpty() || list->size() > MAX_BUTTONS)
        return std::nullopt;

    PedalLayout l;
    for (const auto& v : *list)
    {
        if (! v.isObject())
            return std::nullopt;

        PedalButtonConfig b;
        b.bound = (bool) v.getProperty ("bound", false);

        const auto type = v["type"].toString();
        if (type == "cc")        b.binding.type = PedalMsgType::ControlChange;
        else if (type == "note") b.binding.type = PedalMsgType::Note;
        else if (type == "pc")   b.binding.type = PedalMsgType::ProgramChange;
        else return std::nullopt;

        b.binding.number  = (int) v.getProperty ("number", 0);
        b.binding.channel = (int) v.getProperty ("channel", 1);

        const auto beh = v["behaviour"].toString();
        if (beh == "momentary")      b.behaviour = PedalBehaviour::Momentary;
        else if (beh == "single")    b.behaviour = PedalBehaviour::SinglePerPress;
        else if (beh == "latching")  b.behaviour = PedalBehaviour::LatchingToggle;
        else return std::nullopt;

        b.tap       = actionFromVar (v["tap"]);
        b.hold      = actionFromVar (v["hold"]);
        b.doubleTap = actionFromVar (v["doubleTap"]);
        l.buttons.push_back (b);
    }
    l.sanitise();
    return l;
}
