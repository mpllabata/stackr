#pragma once

#include "DrumWidgets.h"
#include "Theme.h"
#include "../ToneGuides/ToneGuides.h"

#include <functional>
#include <memory>
#include <vector>

//==============================================================================
/**
    ToneGuidesPage (M19) -- "how do I get that sound": artist list + search + tag pills on the left/top, one card per
    signature sound on the right (original gear, the Guitar Rig 7 chain drawn as a row of pedal/amp blocks with their
    starting settings, playing tips, "guitar you own" note, sources). Content: Assets/ToneGuides/guides.json (bundled).

    Pure display; the two actions go back through callbacks (MainComponent wires them to ToneStrip):
      onOpenGuitarRig  -- show the hosted Guitar Rig editor
      onSaveAsTone(n)  -- run the normal Save tone flow with `n` pre-filled
    Message thread only.
*/
class ToneGuidesPage final : public juce::Component
{
public:
    ToneGuidesPage();
    ~ToneGuidesPage() override;

    /** Replaces the content (defaults to the bundled guides). Used by tests / snapshots. */
    void setGuides (std::vector<toneguides::Guide> g);

    std::function<void()> onOpenGuitarRig;
    std::function<void (const juce::String& suggestedName)> onSaveAsTone;

    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    class ArtistList;
    class GuideCard;
    class CardHost;

    void applyFilters();
    bool passesTag (const toneguides::Guide& g) const;

    std::vector<toneguides::Guide> guides;
    juce::String selectedArtist;                    ///< "" = all
    int tagIndex = 0;                               ///< 0 = all, then kTags

    juce::TextEditor search;
    std::vector<std::unique_ptr<miggy::PillButton>> tagButtons;
    miggy::PillButton openRigButton { "Open Guitar Rig" };
    std::unique_ptr<ArtistList> artists;
    juce::Viewport viewport, artistViewport;
    std::unique_ptr<CardHost> host;

    juce::Rectangle<int> headerBottomLine, listColumn;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ToneGuidesPage)
};
