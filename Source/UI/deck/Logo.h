#pragma once
#include <juce_graphics/juce_graphics.h>

namespace miggy::deck
{

/** The Stackr logo (Assets/icon.svg geometry, redrawn natively so it stays crisp at any size and needs no SVG
    parser): rounded dark tile, concentric track rings, green playhead sweep with its head, red record dot.
    The glow filter of the SVG is approximated with a radial gradient. `box` is the tile. */
inline void drawLogo (juce::Graphics& g, juce::Rectangle<float> box)
{
    const float s = box.getWidth() / 824.0f;                       // SVG tile is 824 units, inset 100 in a 1024 canvas
    auto P = [&] (float x, float y) { return juce::Point<float> (box.getX() + (x - 100.0f) * s, box.getY() + (y - 100.0f) * s); };
    const auto c = P (512.0f, 512.0f);

    juce::ColourGradient surface (juce::Colour (0xFF17171A), box.getX(), box.getY(),
                                  juce::Colour (0xFF0A0A0C), box.getX(), box.getBottom(), false);
    surface.addColour (0.55, juce::Colour (0xFF101012));
    g.setGradientFill (surface);
    g.fillRoundedRectangle (box, 185.0f * s);
    g.setColour (juce::Colour (0xFF26262B));
    g.drawRoundedRectangle (box.reduced (0.5f), 185.0f * s, juce::jmax (1.0f, 3.0f * s));

    auto ring = [&] (float r, float w, juce::Colour col)
    {
        g.setColour (col);
        g.drawEllipse (c.x - r * s, c.y - r * s, 2 * r * s, 2 * r * s, w * s);
    };
    ring (308.0f, 14.0f, juce::Colour (0xFF1D1D20));
    ring (242.0f, 20.0f, juce::Colour (0xFF242428));
    ring (164.0f, 16.0f, juce::Colour (0xFF242428));

    // amber overdub arc on the outer ring (300 of 1936 units of circumference)
    {
        juce::Path a;
        a.addCentredArc (c.x, c.y, 308.0f * s, 308.0f * s, 0.0f, 0.0f, 300.0f / 308.0f, true);
        g.setColour (juce::Colour (0xFFF2A33C).withAlpha (0.9f));
        g.strokePath (a, juce::PathStrokeType (14.0f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // green playhead sweep: 12 o'clock clockwise 240 degrees, ends at the head
    const float sweep = juce::degreesToRadians (240.0f);
    juce::Path arc;
    arc.addCentredArc (c.x, c.y, 242.0f * s, 242.0f * s, 0.0f, 0.0f, sweep, true);
    const auto head = P (302.0f, 633.0f);
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xFF3FCF6A), P (100.0f, 100.0f), juce::Colour (0xFF2FA857), P (924.0f, 924.0f), false));
    g.strokePath (arc, juce::PathStrokeType (20.0f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    g.setGradientFill (juce::ColourGradient (juce::Colour (0xFF3FCF6A).withAlpha (0.55f), head, juce::Colour (0xFF3FCF6A).withAlpha (0.0f),
                                             head.translated (60.0f * s, 0.0f), true));
    g.fillEllipse (head.x - 60.0f * s, head.y - 60.0f * s, 120.0f * s, 120.0f * s);
    g.setColour (juce::Colour (0xFF3FCF6A));
    g.fillEllipse (head.x - 26.0f * s, head.y - 26.0f * s, 52.0f * s, 52.0f * s);
    g.setColour (juce::Colour (0xFFEAFBEF));
    g.fillEllipse (head.x - 10.0f * s, head.y - 10.0f * s, 20.0f * s, 20.0f * s);

    g.setColour (juce::Colour (0xFFE5544B));
    g.fillEllipse (c.x - 62.0f * s, c.y - 62.0f * s, 124.0f * s, 124.0f * s);
    g.setColour (juce::Colour (0xFFF4F4F2).withAlpha (0.18f));
    g.drawEllipse (c.x - 62.0f * s, c.y - 62.0f * s, 124.0f * s, 124.0f * s, juce::jmax (0.75f, 6.0f * s));
}

} // namespace miggy::deck
