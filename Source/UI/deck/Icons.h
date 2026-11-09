#pragma once
#include <juce_graphics/juce_graphics.h>

namespace miggy::deck
{

/** Stroke icons from the mockups (24x24 viewBox, no fill, round-less 1.8 stroke), built once as juce::Paths. */
enum class Icon { Play, Songs, Tones, Groups, Pedal, Audio, Drums, Guides, ChevronLeft, ChevronRight, Search, Count };

/** The icon's geometry in 24x24 space (built from the mockup SVG data). */
const juce::Path& iconPath (Icon icon);

/** Strokes `icon` scaled into `box` (the 24x24 viewBox maps to `box`). strokeWidth is in viewBox units. */
void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> box, juce::Colour colour, float strokeWidth = 1.8f);

} // namespace miggy::deck
