#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>

/** Pages of the app. The ORDER of this enum is only an id; the visual order of the sidebar is in Sidebar.cpp. */
enum class Page { Play = 0, Groups, Songs, Tones, PedalSetup, Audio, Drums, ToneGuides, Count };

//==============================================================================
/**
    Sidebar -- design A left rail (76 px wide, #0F0C0A): "S" monogram, then 52 px rounded icon buttons
    (Play, Songs, Tones, Drums, Groups, Pedal), a spacer, and Audio at the bottom. Active page = #241D16
    fill + amber icon; hover = lighter icon + faint fill; disabled = dim icon. Tooltips name every page.
    Message thread only.
*/
class Sidebar final : public juce::Component
{
public:
    static constexpr int width = 76;

    Sidebar();
    ~Sidebar() override;

    void setCurrentPage (Page p);
    Page getCurrentPage() const noexcept { return current; }

    /** Pages whose content does not exist yet can be greyed out (tooltip explains). */
    void setPageEnabled (Page p, bool enabled);

    int getDesiredWidth() const noexcept { return width; }

    std::function<void (Page)> onPageSelected;
    std::function<void()> onAboutRequested;     ///< the logo was clicked (About / credits)

    void resized() override;
    void paint (juce::Graphics& g) override;
    void mouseUp (const juce::MouseEvent& e) override;

private:
    class NavButton;
    std::array<std::unique_ptr<NavButton>, (size_t) Page::Count> buttons;
    Page current = Page::Play;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Sidebar)
};
