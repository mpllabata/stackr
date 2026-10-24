#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <functional>
#include "Theme.h"
#include "../Audio/Groups.h"

//==============================================================================
/**
    GroupHeader - the strip above each group block on the Play screen (M12, replaces SectionHeader).

    Left to right: a letter badge, the group name, a mode chip (FREE / EXCLUSIVE / STEP), and for Step groups
    "STEP x/n" plus the repeat counter ("REPEAT k/N", or "REPEAT k" when the sequence is manual). On the right
    a status chip: NEXT (a change to this group is queued; pulses gently until it lands) or LIVE (flashes
    briefly the moment the group takes over). Click or right-click opens the group menu (owner callback).
    A drop highlight shows where a dragged track row would land. Drawn by hand: big stage-readable targets.
*/
class GroupHeader : public juce::Component, private juce::Timer
{
public:
    struct Info
    {
        int          index = 0;
        juce::String name;                           ///< display name ("Group A" or the user's)
        groups::Mode mode = groups::Mode::Free;
        int          stepPos = 0;                    ///< 1-based position among the steps (Step only)
        int          numSteps = 0;
        int          repeat = 0;                     ///< 1-based current pass (Step only)
        int          repeatTotal = 0;                ///< 0 = no limit shown
        bool operator== (const Info& o) const noexcept
        {
            return index == o.index && name == o.name && mode == o.mode && stepPos == o.stepPos
                && numSteps == o.numSteps && repeat == o.repeat && repeatTotal == o.repeatTotal;
        }
    };

    GroupHeader() = default;
    ~GroupHeader() override { stopTimer(); }

    void setInfo (const Info& i)
    {
        if (info == i) return;
        info = i;
        repaint();
    }

    void setStatus (bool live, bool next)
    {
        if (isLive == live && isNext == next) return;
        if (live && ! isLive)
            startFlash();
        isLive = live;
        isNext = next;
        updateTimer();
        repaint();
    }

    void setDropHighlight (bool on)
    {
        if (drop == on) return;
        drop = on;
        repaint();
    }

    std::function<void()> onMenu;

    void paint (juce::Graphics& g) override
    {
        namespace th = miggy::theme;
        auto b = getLocalBounds();
        g.setColour (th::bgApp);
        g.fillAll();

        if (drop)
        {
            g.setColour (th::stateArmed.withAlpha (0.22f));
            g.fillRoundedRectangle (b.toFloat(), (float) th::radius4);
            g.setColour (th::stateArmed);
            g.drawRoundedRectangle (b.toFloat().reduced (1.0f), (float) th::radius4, 2.0f);
        }
        else if (flash > 0.0f)
        {
            g.setColour (th::statePlay.withAlpha (0.28f * flash));
            g.fillRoundedRectangle (b.toFloat(), (float) th::radius4);
        }

        // Divider line through the middle of the strip
        g.setColour (th::lineHairline);
        g.drawHorizontalLine (b.getCentreY(), 0.0f, (float) b.getWidth());

        // Letter badge
        const auto badge = juce::Rectangle<int> (6, 3, getHeight() - 6, getHeight() - 6);
        g.setColour (isLive ? th::statePlay : th::bgLaneElevated);
        g.fillEllipse (badge.toFloat());
        g.setColour (isLive ? th::bgApp : th::fgPrimary);
        g.setFont (th::displayFont (13.0f, true));
        g.drawText (juce::String::charToString ((juce::juce_wchar) groups::GroupsConfig::letter (info.index)), badge, juce::Justification::centred);

        // Name (on an app-coloured plate so the divider line does not cross it)
        const auto font = th::displayFont (13.0f, true);
        const int nameW = juce::jmin (160, (int) std::ceil (juce::GlyphArrangement::getStringWidth (font, info.name)) + 10);
        const auto nameR = juce::Rectangle<int> (badge.getRight() + 6, 0, nameW, getHeight());
        g.setColour (th::bgApp);
        g.fillRect (nameR);
        g.setColour (th::fgPrimary);
        g.setFont (font);
        g.drawText (info.name, nameR, juce::Justification::centredLeft);

        int x = nameR.getRight() + 4;
        const auto modeText = info.mode == groups::Mode::Free ? "FREE" : (info.mode == groups::Mode::Exclusive ? "EXCLUSIVE" : "STEP");
        x = chip (g, x, modeText, info.mode == groups::Mode::Free ? th::fgSecondary : th::statePlay, false);
        modeChip = { nameR.getRight() + 4, 2, x - (nameR.getRight() + 4), getHeight() - 4 };

        if (info.mode == groups::Mode::Step)
        {
            x += 4;
            x = chip (g, x, "STEP " + juce::String (info.stepPos) + "/" + juce::String (info.numSteps), th::fgSecondary, false);
            if (info.repeat > 0)
            {
                x += 4;
                chip (g, x, "REPEAT " + juce::String (info.repeat) + (info.repeatTotal > 0 ? "/" + juce::String (info.repeatTotal) : juce::String()),
                      th::fgSecondary, false);
            }
        }

        const auto status = juce::Rectangle<int> (getWidth() - 80, 2, 74, getHeight() - 4);
        if (isNext)
        {
            const float a = 0.55f + 0.45f * pulse;
            g.setColour (th::stateArmed.withAlpha (a));
            g.fillRoundedRectangle (status.toFloat(), (float) th::radius4);
            g.setColour (th::bgApp);
            g.setFont (th::labelFont (10.0f, true));
            g.drawText ("NEXT >", status, juce::Justification::centred);
        }
        else if (isLive)
        {
            const auto c = th::statePlay;
            g.setColour (th::bgLane);
            g.fillRoundedRectangle (status.toFloat(), (float) th::radius4);
            g.setColour (c.withAlpha (0.7f + 0.3f * flash));
            g.drawRoundedRectangle (status.toFloat().reduced (0.5f), (float) th::radius4, 1.0f + flash);
            g.setFont (th::labelFont (10.0f, true));
            g.drawText ("LIVE", status, juce::Justification::centred);
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown())
            return;
        if (onMenu)
            onMenu();
    }

private:
    int chip (juce::Graphics& g, int x, const juce::String& text, juce::Colour colour, bool filled) const
    {
        namespace th = miggy::theme;
        const auto font = th::labelFont (10.0f, true);
        const int w = (int) std::ceil (juce::GlyphArrangement::getStringWidth (font, text)) + 16;
        const juce::Rectangle<int> r (x, 2, w, getHeight() - 4);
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
        g.setFont (font);
        g.drawText (text, r, juce::Justification::centred);
        return r.getRight();
    }

    void startFlash()
    {
        flash = 1.0f;
        updateTimer();
    }

    void updateTimer()
    {
        if (isNext || flash > 0.0f) startTimerHz (30);
        else stopTimer();
    }

    void timerCallback() override
    {
        phase += 0.28f;                                  // ~2 Hz at 30 fps: a gentle pulse
        pulse = 0.5f + 0.5f * std::sin (phase);
        if (flash > 0.0f)
            flash = juce::jmax (0.0f, flash - 0.07f);    // ~0.5 s decay
        updateTimer();
        repaint();
    }

    Info info;
    bool isLive = false, isNext = false, drop = false;
    float pulse = 1.0f, phase = 0.0f, flash = 0.0f;
    juce::Rectangle<int> modeChip;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupHeader)
};

//==============================================================================
/** The "+ new group" drop target shown while a track row is being dragged (when a group is still free). */
class GroupDropZone : public juce::Component
{
public:
    GroupDropZone() = default;
    void setHot (bool h)
    {
        if (hot == h) return;
        hot = h;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        namespace th = miggy::theme;
        auto r = getLocalBounds().toFloat().reduced (2.0f);
        g.setColour (th::bgApp.withAlpha (0.88f));
        g.fillRoundedRectangle (r, (float) th::radius8);
        g.setColour (hot ? th::stateArmed : th::fgTertiary);
        const float dashes[] = { 6.0f, 4.0f };
        juce::Path p;
        p.addRoundedRectangle (r, (float) th::radius8);
        juce::Path dashed;
        juce::PathStrokeType (hot ? 2.0f : 1.0f).createDashedStroke (dashed, p, dashes, 2);
        g.fillPath (dashed);
        g.setFont (th::labelFont (13.0f, true));
        g.drawText ("+ New group  -  drop the track here", getLocalBounds(), juce::Justification::centred);
    }

private:
    bool hot = false;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupDropZone)
};
