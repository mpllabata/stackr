#include "Sidebar.h"
#include "Theme.h"
#include "deck/Icons.h"
#include "deck/Logo.h"

namespace th = miggy::theme;
namespace dk = miggy::deck;

namespace
{
    struct Entry { Page page; dk::Icon icon; const char* tip; };

    // Visual order, top to bottom. Audio is pinned to the bottom (after a spacer).
    constexpr Entry kTop[] = {
        { Page::Play,       dk::Icon::Play,   "Play" },
        { Page::Songs,      dk::Icon::Songs,  "Songs and set lists" },
        { Page::Tones,      dk::Icon::Tones,  "Tones" },
        { Page::ToneGuides, dk::Icon::Guides, "Tone guides" },
        { Page::Drums,      dk::Icon::Drums,  "Drums" },
        { Page::Groups,     dk::Icon::Groups, "Groups and track settings" },
        { Page::PedalSetup, dk::Icon::Pedal,  "Pedal setup" },
    };
    constexpr Entry kBottom = { Page::Audio, dk::Icon::Audio, "Audio settings" };

    constexpr int kButton = 52, kGap = 8, kTop0 = 16;
    constexpr int kMonogramH = 40, kMonogramGap = 14;

    const Entry& entryFor (Page p)
    {
        for (auto& e : kTop)
            if (e.page == p)
                return e;
        return kBottom;
    }
}

//==============================================================================
class Sidebar::NavButton final : public juce::Button
{
public:
    NavButton (const Entry& e, Sidebar& o) : juce::Button (e.tip), entry (e), owner (o)
    {
        setTooltip (e.tip);
        setWantsKeyboardFocus (false);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const bool active = owner.current == entry.page;
        auto r = getLocalBounds().toFloat().reduced (0.5f);

        juce::Colour icon = th::fgSecondary;
        if (! isEnabled())
            icon = th::fgDisabled;
        else if (active)
            icon = th::statePlay;
        else if (over || down)
            icon = th::fgPrimary;

        if (active)
        {
            g.setColour (th::bgLaneElevated);
            g.fillRoundedRectangle (r, 12.0f);
            g.setColour (th::lineBorder);
            g.drawRoundedRectangle (r, 12.0f, 1.0f);
        }
        else if (isEnabled() && (over || down))
        {
            g.setColour (th::bgBlock.withAlpha (down ? 1.0f : 0.85f));
            g.fillRoundedRectangle (r, 12.0f);
        }

        dk::drawIcon (g, entry.icon, juce::Rectangle<float> (22.0f, 22.0f).withCentre (r.getCentre()), icon, 1.8f);
    }

private:
    Entry entry;
    Sidebar& owner;
};

//==============================================================================
Sidebar::Sidebar()
{
    auto add = [this] (const Entry& e)
    {
        auto b = std::make_unique<NavButton> (e, *this);
        b->onClick = [this, p = e.page]
        {
            setCurrentPage (p);
            if (onPageSelected)
                onPageSelected (p);
        };
        addAndMakeVisible (*b);
        buttons[(size_t) e.page] = std::move (b);
    };
    for (auto& e : kTop)
        add (e);
    add (kBottom);

    setCurrentPage (Page::Play);
}

Sidebar::~Sidebar() = default;

void Sidebar::setPageEnabled (Page p, bool enabled)
{
    auto& b = buttons[(size_t) p];
    if (b == nullptr)
        return;
    b->setEnabled (enabled);
    b->setTooltip (enabled ? juce::String (entryFor (p).tip) : juce::String (entryFor (p).tip) + " (coming soon)");
}

void Sidebar::setCurrentPage (Page p)
{
    if (current == p)
        return;
    current = p;
    for (auto& b : buttons)
        if (b != nullptr)
            b->repaint();
}

void Sidebar::resized()
{
    const int x = (getWidth() - kButton) / 2;
    int y = kTop0 + kMonogramH + kMonogramGap;
    for (auto& e : kTop)
    {
        buttons[(size_t) e.page]->setBounds (x, y, kButton, kButton);
        y += kButton + kGap;
    }
    buttons[(size_t) Page::Audio]->setBounds (x, getHeight() - kTop0 - kButton, kButton, kButton);
}

void Sidebar::paint (juce::Graphics& g)
{
    g.fillAll (th::bgSidebar);
    g.setColour (th::lineHairline);
    g.fillRect (getWidth() - 1, 0, 1, getHeight());

    dk::drawLogo (g, juce::Rectangle<float> ((float) kMonogramH, (float) kMonogramH)
                         .withCentre ({ (float) (getWidth() - 1) * 0.5f, (float) (kTop0 + kMonogramH / 2) }));
}

void Sidebar::mouseUp (const juce::MouseEvent& e)
{
    if (onAboutRequested && e.mouseWasClicked() && e.y < kTop0 + kMonogramH + kMonogramGap)
        onAboutRequested();
}
