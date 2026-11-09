#include "Icons.h"
#include <array>
#include <juce_gui_basics/juce_gui_basics.h>

namespace miggy::deck
{

namespace
{
    juce::Path svg (const char* d) { return juce::Drawable::parseSVGPath (d); }

    void circle (juce::Path& p, float cx, float cy, float r) { p.addEllipse (cx - r, cy - r, 2 * r, 2 * r); }

    std::array<juce::Path, (size_t) Icon::Count> build()
    {
        std::array<juce::Path, (size_t) Icon::Count> a;

        // Play: two reels joined by a tape
        { auto& p = a[(size_t) Icon::Play]; circle (p, 7, 12, 4); circle (p, 17, 12, 4); p.addPath (svg ("M7 16h10")); }
        // Songs: note
        { auto& p = a[(size_t) Icon::Songs]; p.addPath (svg ("M9 18V5l11-2v13")); circle (p, 6, 18, 3); circle (p, 17, 16, 3); }
        // Tones: three sliders
        { auto& p = a[(size_t) Icon::Tones]; p.addPath (svg ("M4 6h16M4 12h16M4 18h16")); circle (p, 9, 6, 2); circle (p, 15, 12, 2); circle (p, 7, 18, 2); }
        // Groups: 2 over 1
        { auto& p = a[(size_t) Icon::Groups];
          p.addRoundedRectangle (3.0f, 4.0f, 8.0f, 7.0f, 1.5f); p.addRoundedRectangle (13.0f, 4.0f, 8.0f, 7.0f, 1.5f);
          p.addRoundedRectangle (3.0f, 13.0f, 18.0f, 7.0f, 1.5f); }
        // Pedal
        { auto& p = a[(size_t) Icon::Pedal]; p.addRoundedRectangle (3.0f, 8.0f, 18.0f, 10.0f, 2.0f); circle (p, 8, 13, 2); circle (p, 16, 13, 2);
          p.addPath (svg ("M8 8V5M16 8V5")); }
        // Audio: level bars
        { auto& p = a[(size_t) Icon::Audio]; p.addPath (svg ("M4 10v4M8 7v10M12 4v16M16 8v8M20 11v2")); }
        // Guides: an open book
        { auto& p = a[(size_t) Icon::Guides]; p.addPath (svg ("M12 6v13M12 6C10 4.5 6.5 4 3.5 4.5v13.5c3-.5 6.5 0 8.5 1.5M12 6c2-1.5 5.5-2 8.5-1.5v13.5c-3-.5-6.5 0-8.5 1.5")); }
        // Drums (from Drums mockup)
        { auto& p = a[(size_t) Icon::Drums]; p.addEllipse (4.0f, 6.0f, 16.0f, 6.0f); p.addPath (svg ("M4 9v6c0 1.7 3.6 3 8 3s8-1.3 8-3V9")); p.addPath (svg ("M15 3l4-2M9 3L5 1")); }
        a[(size_t) Icon::ChevronLeft]  .addPath (svg ("M15 6l-6 6 6 6"));
        a[(size_t) Icon::ChevronRight] .addPath (svg ("M9 6l6 6-6 6"));
        { auto& p = a[(size_t) Icon::Search]; circle (p, 11, 11, 7); p.addPath (svg ("M20 20l-4-4")); }
        return a;
    }
}

const juce::Path& iconPath (Icon icon)
{
    static const auto paths = build();
    return paths[(size_t) icon];
}

void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> box, juce::Colour colour, float strokeWidth)
{
    const float s = juce::jmin (box.getWidth(), box.getHeight()) / 24.0f;
    const auto origin = box.getCentre() - juce::Point<float> (12.0f * s, 12.0f * s);
    const auto t = juce::AffineTransform::scale (s).translated (origin);
    g.setColour (colour);
    g.strokePath (iconPath (icon), juce::PathStrokeType (strokeWidth * s), t);
}

} // namespace miggy::deck
