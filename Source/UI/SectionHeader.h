#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include "Theme.h"
#include "../Audio/Sections.h"

//==============================================================================
/**
    SectionHeader - the divider strip above each section block on the Play screen
    (only shown when there is more than one section).

    Left to right: "SECTION n", a mode chip (SWITCHING / FREE, click to toggle), a tail chip
    (outgoing fade, click to cycle 30 / 100 / 250 ms; switching sections only), and on the right
    a status chip: NEXT (switch queued to this section, lands on the next loop boundary) or LIVE
    (this is the sounding switching section). Drawn and hit-tested by hand (big stage-readable
    targets, no child widgets).
*/
class SectionHeader : public juce::Component
{
public:
    SectionHeader() = default;

    void setInfo (int sectionIndex, bool switching, int tailMs)
    {
        if (index == sectionIndex && isSwitching == switching && tail == tailMs)
            return;
        index = sectionIndex; isSwitching = switching; tail = tailMs;
        repaint();
    }

    void setStatus (bool live, bool next)
    {
        if (isLive == live && isNext == next)
            return;
        isLive = live; isNext = next;
        repaint();
    }

    std::function<void()> onToggleMode;
    std::function<void()> onCycleTail;

    void paint (juce::Graphics& g) override
    {
        namespace th = miggy::theme;
        auto b = getLocalBounds();
        g.setColour (th::bgApp);
        g.fillAll();

        // Divider line through the middle of the strip
        g.setColour (th::lineHairline);
        g.drawHorizontalLine (b.getCentreY(), 0.0f, (float) b.getWidth());

        const auto bg = th::bgApp;
        g.setColour (th::fgPrimary);
        g.setFont (th::displayFont (13.0f, true));
        const auto labelArea = labelRect();
        g.setColour (bg);  g.fillRect (labelArea.expanded (4, 0));
        g.setColour (th::fgPrimary);
        g.drawText ("SECTION " + juce::String (index + 1), labelArea, juce::Justification::centredLeft);

        drawChip (g, modeRect(), isSwitching ? "SWITCHING" : "FREE",
                  isSwitching ? th::statePlay : th::fgSecondary, false);

        if (isSwitching)
            drawChip (g, tailRect(), "FADE " + juce::String (tail) + " MS", th::fgSecondary, false);

        if (isNext)
            drawChip (g, statusRect(), "NEXT >", th::stateArmed, true);
        else if (isLive && isSwitching)
            drawChip (g, statusRect(), "LIVE", th::statePlay, false);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown())
            return;
        if (modeRect().contains (e.getPosition()) && onToggleMode)
            onToggleMode();
        else if (isSwitching && tailRect().contains (e.getPosition()) && onCycleTail)
            onCycleTail();
    }

private:
    juce::Rectangle<int> labelRect()  const { return { 8, 0, 96, getHeight() }; }
    juce::Rectangle<int> modeRect()   const { return { 108, 2, 104, getHeight() - 4 }; }
    juce::Rectangle<int> tailRect()   const { return { 218, 2, 96, getHeight() - 4 }; }
    juce::Rectangle<int> statusRect() const { return { getWidth() - 76, 2, 72, getHeight() - 4 }; }

    static void drawChip (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& text,
                          juce::Colour colour, bool filled)
    {
        namespace th = miggy::theme;
        auto f = r.toFloat();
        if (filled)
        {
            g.setColour (colour);
            g.fillRoundedRectangle (f, (float) th::radius4);
            g.setColour (th::bgApp);
        }
        else
        {
            g.setColour (th::bgLane);
            g.fillRoundedRectangle (f, (float) th::radius4);
            g.setColour (colour.withAlpha (0.7f));
            g.drawRoundedRectangle (f.reduced (0.5f), (float) th::radius4, 1.0f);
            g.setColour (colour);
        }
        g.setFont (th::labelFont (10.0f, true));
        g.drawText (text, r, juce::Justification::centred);
    }

    int  index = 0;
    bool isSwitching = true;
    int  tail = 30;
    bool isLive = false;
    bool isNext = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SectionHeader)
};
