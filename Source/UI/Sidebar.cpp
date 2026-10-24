#include "Sidebar.h"
#include "Theme.h"

namespace th = miggy::theme;

const std::array<Sidebar::Entry, (size_t) Page::Count>& Sidebar::entries()
{
    static const std::array<Entry, (size_t) Page::Count> e {{
        { "Play",              "P", true  },
        { "Groups",            "G", true  },
        { "Songs & Set Lists", "S", true  },
        { "Tones",             "T", true  },
        { "Pedal Setup",       "M", true  },
        { "Audio",             "A", true  },
        { "Drums (soon)",      "D", false },
    }};
    return e;
}

Sidebar::Sidebar()
{
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        auto& b = buttons[i];
        b.setClickingTogglesState (false);
        b.setEnabled (entries()[i].enabled);
        b.setColour (juce::TextButton::textColourOffId, entries()[i].enabled ? th::fgSecondary : th::fgDisabled);
        b.setColour (juce::TextButton::textColourOnId, th::statePlay);
        b.setTooltip (entries()[i].full);
        b.onClick = [this, i]
        {
            setCurrentPage ((Page) i);
            if (onPageSelected)
                onPageSelected ((Page) i);
        };
        addAndMakeVisible (b);
    }

    collapseButton.setColour (juce::TextButton::textColourOffId, th::fgTertiary);
    collapseButton.setTooltip ("Collapse / expand the sidebar");
    collapseButton.onClick = [this]
    {
        setCollapsed (! collapsed);
        if (onCollapsedChanged)
            onCollapsedChanged();
    };
    addAndMakeVisible (collapseButton);

    refreshLabels();
    setCurrentPage (Page::Play);
}

void Sidebar::refreshLabels()
{
    for (size_t i = 0; i < buttons.size(); ++i)
        buttons[i].setButtonText (collapsed ? entries()[i].initial : entries()[i].full);
    collapseButton.setButtonText (collapsed ? ">>" : "<<");
}

void Sidebar::setCurrentPage (Page p)
{
    current = p;
    for (size_t i = 0; i < buttons.size(); ++i)
        buttons[i].setToggleState ((Page) i == p, juce::dontSendNotification);
    repaint();
}

void Sidebar::setCollapsed (bool shouldCollapse)
{
    collapsed = shouldCollapse;
    refreshLabels();
    resized();
}

void Sidebar::resized()
{
    auto r = getLocalBounds().reduced (4, 8);
    for (auto& b : buttons)
        b.setBounds (r.removeFromTop (collapsed ? 34 : 38).reduced (0, 2));
    collapseButton.setBounds (r.removeFromBottom (28).reduced (0, 2));
}

void Sidebar::paint (juce::Graphics& g)
{
    g.fillAll (th::bgLane);
    g.setColour (th::lineHairline);
    g.drawVerticalLine (getWidth() - 1, 0.0f, (float) getHeight());

    const auto& b = buttons[(size_t) current];
    g.setColour (th::stateOverdub);
    g.fillRect (0, b.getY() + 4, 3, b.getHeight() - 8);
}
