#pragma once

#include "DrumWidgets.h"

#include <functional>

//==============================================================================
/** DrumIndicator (M14) -- compact drum status for the top strip of the Play screen: [> DRUMS] groove name [FILL].
    Clicking the name opens the Drums page. Pure view: MainComponent feeds it via set() from its timer. */
class DrumIndicator final : public juce::Component
{
public:
    DrumIndicator()
    {
        for (auto* b : { &toggle, &fill })
            addAndMakeVisible (*b);
        toggle.onClick = [this] { if (onToggle) onToggle(); };
        fill.onClick = [this] { if (onFill) onFill(); };
        setInterceptsMouseClicks (true, true);
    }

    struct View
    {
        bool hasGroove = false;
        bool running = false;
        bool armed = false;
        bool fillPlaying = false;
        juce::String name;      ///< groove name ("" = none)
    };

    void set (const View& v)
    {
        if (v.hasGroove == view.hasGroove && v.running == view.running && v.armed == view.armed
            && v.fillPlaying == view.fillPlaying && v.name == view.name)
            return;
        view = v;
        toggle.setToggleState (v.running || v.armed, juce::dontSendNotification);
        toggle.setButtonText (v.running ? "STOP" : (v.armed ? "ARMED" : "DRUMS"));
        toggle.setEnabled (v.hasGroove);
        fill.setEnabled (v.hasGroove && v.running);
        fill.setToggleState (v.fillPlaying, juce::dontSendNotification);
        fill.setAccent (miggy::theme::stateRec);
        repaint();
    }

    std::function<void()> onToggle, onFill, onOpenPage;

    void paint (juce::Graphics& g) override
    {
        namespace th = miggy::theme;
        g.setColour (view.hasGroove ? th::fgPrimary : th::fgTertiary);
        g.setFont (th::labelFont (13.0f, true));
        g.drawText (view.hasGroove ? view.name : juce::String ("No drums"), nameArea, juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        toggle.setBounds (r.removeFromLeft (64).reduced (0, 3));
        fill.setBounds (r.removeFromRight (48).reduced (0, 3));
        nameArea = r.reduced (8, 0);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (nameArea.contains (e.getPosition()) && onOpenPage)
            onOpenPage();
    }

private:
    miggy::PillButton toggle { "DRUMS" }, fill { "FILL" };
    juce::Rectangle<int> nameArea;
    View view;
};
