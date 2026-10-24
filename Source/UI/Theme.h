#pragma once
#include "../Audio/LoopEngine.h"
#include <juce_graphics/juce_graphics.h>
#include "deck/Fonts.h"

namespace miggy::theme
{

//==============================================================================
// Colour tokens -- "Tape Deck" design system, design A ("deck" UI, mockups Main/Groups/Drums). Single source of truth.
// No hard-coded colours in components after this.
//==============================================================================

// Surfaces
static const juce::Colour bgApp          = juce::Colour (0xFF14100D);  ///< Window background
static const juce::Colour bgLane         = juce::Colour (0xFF1C1712);  ///< Track lane surface
static const juce::Colour bgLaneElevated = juce::Colour (0xFF241D16);  ///< Active/selected lane

// Drums page (M14)
static const juce::Colour bgPanel        = juce::Colour (0xFF0F0C0A);  ///< Side panels (sidebar-dark)
static const juce::Colour bgCard         = juce::Colour (0xFF1A1511);  ///< Groove card
static const juce::Colour bgCardActive   = juce::Colour (0xFF211A13);  ///< Playing / hovered card
static const juce::Colour lineStrong     = juce::Colour (0xFF3A2E22);  ///< Pill / card outlines
static const juce::Colour lineInSong     = juce::Colour (0xFF7A5A2A);  ///< Card border when used by the song
static const juce::Colour stepEmpty      = juce::Colour (0xFF221B15);  ///< Empty step cell
static const juce::Colour stepHit        = juce::Colour (0xFFF3E6CC);  ///< Step cell at the playhead
static const juce::Colour drumHat        = juce::Colour (0xFFC9BDA6);  ///< Hat row / soft text

// Lines / separators
static const juce::Colour lineHairline = juce::Colour (0xFF2A2119);  ///< Lane borders, dividers
static const juce::Colour lineBorder   = juce::Colour (0xFF3A2E22);  ///< Control / chip / button borders
static const juce::Colour lineActiveGlow = juce::Colour (0xFF332920); ///< Active lane inset border

// Deck design A additions
static const juce::Colour bgSidebar       = juce::Colour (0xFF0F0C0A);  ///< Sidebar + footer strip
static const juce::Colour bgBlock         = juce::Colour (0xFF1A1511);  ///< Group block / card (live)
static const juce::Colour bgBlockIdle     = juce::Colour (0xFF16120E);  ///< Group block (idle)
static const juce::Colour lineBlockIdle   = juce::Colour (0xFF221B15);  ///< Idle group block border
static const juce::Colour lineNext        = juce::Colour (0xFF7A6A2A);  ///< "NEXT" group block border
static const juce::Colour playhead        = juce::Colour (0xFFF3E6CC);  ///< Playhead line
static const juce::Colour fgSoft          = juce::Colour (0xFFC9BDA6);  ///< Sentence / description text
static const juce::Colour waveIdle        = juce::Colour (0xFF5A4B3A);  ///< Waveform, not yet played
static const juce::Colour waveIdleDim     = juce::Colour (0xFF3A3028);  ///< Waveform in an idle group
static const juce::Colour waveArmed       = juce::Colour (0xFF3A321C);  ///< Waveform placeholder while armed
static const juce::Colour waveNotYet      = juce::Colour (0xFF241D16);  ///< Not yet recorded part of a lane

// Neutral chrome (text / icons)
static const juce::Colour fgPrimary       = juce::Colour (0xFFE8DDC9);  ///< Wordmark, key labels
static const juce::Colour fgSecondary     = juce::Colour (0xFF9A8F7A);  ///< Secondary labels
static const juce::Colour fgTertiary      = juce::Colour (0xFF6B5F4E);  ///< Meta (units, hints)
static const juce::Colour fgDisabled      = juce::Colour (0xFF4A4038);  ///< Empty-track number, inactive
static const juce::Colour fgKnobIndicator = juce::Colour (0xFFCFC3AC);  ///< Fader/knob pointers

// State colours
static const juce::Colour stateRec      = juce::Colour (0xFFD4674A);  ///< Recording (rust/oxide)
static const juce::Colour statePlay     = juce::Colour (0xFFE0A349);  ///< Playing (warm amber)
static const juce::Colour stateOverdub  = juce::Colour (0xFFC98A34);  ///< Overdubbing (deeper amber)
static const juce::Colour stateArmed    = juce::Colour (0xFFE0C23F);  ///< Armed (brass yellow)
static const juce::Colour stateStopped  = juce::Colour (0xFF6B5F4E);  ///< Stopped (muted warm grey)
static const juce::Colour stateEmpty    = juce::Colour (0xFF4A4038);  ///< Empty (dim oxide-brown)

//==============================================================================
// Spacing & corner radii
//==============================================================================

static constexpr int space4  = 4;
static constexpr int space8  = 8;
static constexpr int space12 = 12;
static constexpr int space16 = 16;
static constexpr int space22 = 22;

static constexpr int radius4  = 4;   ///< Chips / meter corners
static constexpr int radius8  = 8;   ///< Lane corners
static constexpr int radius12 = 12;  ///< Panel / window corners

//==============================================================================
// Helpers
//==============================================================================

/** Map a loop state to its canonical colour token. */
inline juce::Colour stateColour (LoopState state)
{
    switch (state)
    {
        case LoopState::Empty:       return stateEmpty;
        case LoopState::Recording:   return stateRec;
        case LoopState::Playing:     return statePlay;
        case LoopState::Overdubbing: return stateOverdub;
        case LoopState::Stopped:     return stateStopped;
        case LoopState::Armed:       return stateArmed;
    }
    return stateEmpty; // default fallback
}

/** Display face: Barlow Condensed (bundled, SIL OFL) -- wordmark, group names, big labels. */
inline juce::Font displayFont (float px, bool bold = false)
{
    return deck::Fonts::make (deck::Face::BarlowCondensed, px, bold ? 700 : 600);
}

/** Body face: Barlow (bundled, SIL OFL). */
inline juce::Font labelFont (float px, bool bold = false)
{
    return deck::Fonts::make (deck::Face::Barlow, px, bold ? 600 : 500);
}

/** Tabular numerals for live values: JetBrains Mono (bundled, SIL OFL). Digits never jitter. */
inline juce::Font numericFont (float px)
{
    return deck::Fonts::make (deck::Face::JetBrainsMono, px, 500);
}

/** Interpolate between two colours (used by state-crossfade animation). */
inline juce::Colour interpolate (juce::Colour c1, juce::Colour c2, float alpha)
{
    return c1.interpolatedWith (c2, alpha);
}

} // namespace miggy::theme
