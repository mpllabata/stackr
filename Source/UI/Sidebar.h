#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>

enum class Page { Play = 0, Groups, Songs, Tones, PedalSetup, Audio, Drums, Count };

//==============================================================================
/**
    Sidebar -- left navigation: Play · Groups · Songs & Set Lists · Tones · Pedal Setup · Audio (Drums greyed,
    "coming soon"). Collapsible to a thin strip of initials so Play stays clean. Message thread only.
*/
class Sidebar final : public juce::Component
{
public:
    static constexpr int expandedWidth  = 150;
    static constexpr int collapsedWidth = 40;

    Sidebar();

    void setCurrentPage (Page p);
    Page getCurrentPage() const noexcept { return current; }
    void setCollapsed (bool shouldCollapse);
    bool isCollapsed() const noexcept { return collapsed; }
    int getDesiredWidth() const noexcept { return collapsed ? collapsedWidth : expandedWidth; }

    std::function<void (Page)> onPageSelected;
    std::function<void()> onCollapsedChanged;   ///< fired after the user toggles (owner re-lays out + persists)

    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    void refreshLabels();

    struct Entry { const char* full; const char* initial; bool enabled; };
    static const std::array<Entry, (size_t) Page::Count>& entries();

    std::array<juce::TextButton, (size_t) Page::Count> buttons;
    juce::TextButton collapseButton;
    Page current = Page::Play;
    bool collapsed = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Sidebar)
};
