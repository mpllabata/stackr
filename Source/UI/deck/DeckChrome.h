#pragma once
// Header (84 px) and footer (92 px) of the Play screen, design A.
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>

#include "Motion.h"
#include "Widgets.h"

namespace miggy::deck
{

//==============================================================================
class DeckHeader final : public juce::Component,
                         public juce::TooltipClient
{
public:
    static constexpr int height = 84;

    struct View
    {
        juce::String subtitle;           ///< "Song 3/8 - Harbour Lights"
        double bpm = 0.0;                ///< 0 = unknown -> "--"
        int beatsPerBar = 4;
        bool compound = false;           ///< 6/8, 9/8, 12/8 (BPM counts dotted quarters)
        bool setTempo = false;           ///< tempo mode (the TEMPO block says so in its tooltip)
        bool operator== (const View& o) const noexcept
        {
            return subtitle == o.subtitle && bpm == o.bpm && beatsPerBar == o.beatsPerBar && compound == o.compound && setTempo == o.setTempo;
        }
    };

    DeckHeader();

    void setView (const View& v);
    /** Position in the bar. `valid=false` shows dashes. Cheap: repaints only the counter / dots, only on change. */
    void setPosition (bool valid, bool countIn, long long bar, int beat);
    void frame (double nowSec);

    /** Area between the wordmark column and the TEMPO block, where the owner places latency / glitch LED / FILE. */
    juce::Rectangle<int> getExtrasArea() const noexcept { return extras; }

    std::function<void()> onTempoClicked;

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    juce::String getTooltip() override { return hotTempo ? "Tempo, time signature and click - click to open the controls" : juce::String(); }

private:
    View view;
    bool posValid = false, countIn = false;
    long long bar = 1;
    int beat = 0;
    juce::String barBeatText { "-.-" };
    juce::String bpmText { "--" };
    std::array<AnimatedValue, 12> dotMix;
    bool hotTempo = false;

    juce::Rectangle<int> wordmark, tempoBlock, barBeatBlock, dotsBlock, extras;
    juce::Rectangle<float> dividerRect;
    juce::Font wordFont, subFont, labelFont, bigMono, midMono, smallMono;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DeckHeader)
};

//==============================================================================
class DeckFooter final : public juce::Component
{
public:
    static constexpr int height = 92;

    struct View
    {
        juce::String toneLabel { "TONE" };   ///< "TONE 2/4 - GUITAR RIG 7"
        juce::String toneName { "-" };
        juce::String hintLine1, hintLine2;
        bool clickOn = false;
        bool operator== (const View& o) const noexcept
        {
            return toneLabel == o.toneLabel && toneName == o.toneName && hintLine1 == o.hintLine1
                && hintLine2 == o.hintLine2 && clickOn == o.clickOn;
        }
    };

    DeckFooter();

    void setView (const View& v);

    /** Free space between the tone block and the hint text for the input meter / gain knobs. */
    juce::Rectangle<int> getControlsArea() const noexcept { return controls; }

    std::function<void()> onPrevTone, onNextTone, onToggleClick, onToneNameClicked;

    void paint (juce::Graphics& g) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    View view;
    RoundIconButton prevButton { Icon::ChevronLeft }, nextButton { Icon::ChevronRight };
    ChipToggle clickButton { "CLICK" };
    juce::Rectangle<int> toneBlock, controls, hintArea;
    bool hotTone = false;
    juce::Font labelFont, nameFont, hintFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DeckFooter)
};

} // namespace miggy::deck
