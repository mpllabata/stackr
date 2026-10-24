#include "TempoGrid.h"

#include <juce_core/juce_core.h>

namespace tempo
{
void TempoState::sanitise() noexcept
{
    bpm = clampBpm (bpm);
    beatsPerBar = std::clamp (beatsPerBar, MIN_BEATS_PER_BAR, MAX_BEATS_PER_BAR);
    if (compound)
        beatsPerBar = std::min (beatsPerBar, 4);   // 6/8, 9/8, 12/8
    countInBars = std::clamp (countInBars, 0, MAX_COUNT_IN_BARS);
    clickLevel = std::clamp (clickLevel, 0.0f, 1.0f);
}

std::string TempoState::toJson() const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("version", 1);
    o->setProperty ("mode", mode == Mode::SetTempo ? "set" : "free");
    o->setProperty ("bpm", bpm);
    o->setProperty ("beatsPerBar", beatsPerBar);
    if (compound)
        o->setProperty ("compound", true);   // omitted for simple meters: files stay identical to older builds
    o->setProperty ("countInBars", countInBars);
    o->setProperty ("metronomeOn", metronomeOn);
    o->setProperty ("clickLevel", (double) clickLevel);
    return juce::JSON::toString (juce::var (o), true).toStdString();
}

bool TempoState::fromJson (const std::string& text, TempoState& out)
{
    const auto root = juce::JSON::parse (juce::String (text));
    if (! root.isObject())
        return false;

    TempoState s;
    const auto modeStr = root["mode"].toString();
    if (modeStr == "set")        s.mode = Mode::SetTempo;
    else if (modeStr == "free")  s.mode = Mode::Free;
    else return false;

    if (root.hasProperty ("bpm"))          s.bpm = (double) root["bpm"];
    if (root.hasProperty ("beatsPerBar"))  s.beatsPerBar = (int) root["beatsPerBar"];
    if (root.hasProperty ("compound"))     s.compound = root["compound"].isBool() && (bool) root["compound"];
    if (root.hasProperty ("countInBars"))  s.countInBars = (int) root["countInBars"];
    if (root.hasProperty ("metronomeOn"))  s.metronomeOn = (bool) root["metronomeOn"];
    if (root.hasProperty ("clickLevel"))   s.clickLevel = (float) (double) root["clickLevel"];
    if (! std::isfinite (s.bpm) || ! std::isfinite (s.clickLevel))
        return false;

    s.sanitise();
    out = s;
    return true;
}
} // namespace tempo
