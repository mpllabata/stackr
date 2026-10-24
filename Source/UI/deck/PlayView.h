#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

#include "DeckChrome.h"
#include "GroupBlock.h"

namespace miggy::deck
{

/** The Play screen: header, group blocks with track lanes, optional tone / tempo drawers, footer.

    Owns the ONE display-refresh clock (juce::VBlankAttachment) that drives all motion; each tick reads the
    audio-thread atomics through the lanes, advances the animations and repaints only dirty rectangles.
    Foreign widgets (tempo strip, tone strip, meter, knobs, latency, glitch LED, FILE) are placed into their
    slots here but stay owned by MainComponent. Message thread only.                                      */
class PlayView final : public juce::Component
{
public:
    struct Slots
    {
        juce::Component* tempoStrip = nullptr;     ///< shown in the tempo drawer (under the header)
        juce::Component* toneStrip = nullptr;      ///< shown in the tone drawer (above the footer)
        juce::Component* inputMeter = nullptr;     ///< footer, left of the knobs
        juce::Component* inputGain = nullptr;
        juce::Component* monitorGain = nullptr;
        juce::Component* latency = nullptr;        ///< header extras (right to left: FILE, glitch LED, latency)
        juce::Component* glitch = nullptr;
        juce::Component* fileButton = nullptr;
        juce::Component* drum = nullptr;           ///< compact drum status (header extras, between glitch LED and latency)
    };

    PlayView();
    ~PlayView() override;

    DeckHeader header;
    GroupsView groups;
    DeckFooter footer;

    void setSlots (const Slots& s);
    /** Re-run slot placement (also re-parents header extras back from another page). */
    void refreshSlots() { resized(); }
    void setTempoDrawerOpen (bool open);
    void setToneDrawerOpen (bool open);
    bool isTempoDrawerOpen() const noexcept { return tempoOpen; }
    bool isToneDrawerOpen() const noexcept { return toneOpen; }

    /** Extra per-frame work (header position sampling), runs on the same display tick. */
    std::function<void (double nowSec)> onFrame;

    void paint (juce::Graphics& g) override { g.fillAll (theme::bgApp); }
    void resized() override;

private:
    void tick (double ts);
    void reportPerf (double nowSec);

    Slots slots;
    bool tempoOpen = false, toneOpen = false;
    double lastTs = 0.0, lastReport = 0.0;
    juce::VBlankAttachment vblank;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayView)
};

} // namespace miggy::deck
