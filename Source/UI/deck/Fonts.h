#pragma once
#include <juce_graphics/juce_graphics.h>

namespace miggy::deck
{

enum class Face { Barlow, BarlowCondensed, JetBrainsMono };

/** Bundled typefaces (Barlow, Barlow Condensed, JetBrains Mono -- all SIL OFL, see Assets/Fonts).
    Fonts are cached per (face, weight); `make()` is cheap but still builds a juce::Font, so components
    that paint every frame should keep their Font objects as members. Message thread only. */
struct Fonts
{
    /** Registers the embedded typefaces (idempotent; also called lazily by make()). */
    static void registerAll();

    /** `px` is the CSS pixel font size from the mockups. `weight`: 400/500/600/700 (Mono: <=600 Medium, else Bold).
        `trackingPx` is CSS letter-spacing in px. */
    static juce::Font make (Face face, float px, int weight, float trackingPx = 0.0f);
};

} // namespace miggy::deck
